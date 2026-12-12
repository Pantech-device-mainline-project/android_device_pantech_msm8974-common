/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * Keep the face detection of the hammerhead image library alive across
 * stream off.
 *
 * At stream off the session stops its modules in pipeline order, so the
 * face detection module frees its frame buffer before the ISP behind it
 * has stopped. A frame the ISP diverts in between is copied to the freed
 * buffer, a NULL pointer, and the camera daemon dies with every picture
 * taken. The copy is a memcpy() through the library's PLT: point that slot
 * at a wrapper that drops copies to NULL. The module then hands the frame
 * to its stopped engine, which refuses it.
 */

#define LOG_TAG "faceproc_shim"

#include <elf.h>
#include <link.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <log/log.h>

#define MODULE_NAME "libmmcamera2_imglib_modules.so"
#define MODULE "/" MODULE_NAME

static void *(*orig_memcpy)(void *, const void *, size_t);

static void *safe_memcpy(void *dst, const void *src, size_t n)
{
    if (!dst && n) {
        ALOGW("dropped a copy of %zu bytes to NULL", n);
        return dst;
    }
    return orig_memcpy(dst, src, n);
}

struct module_info {
    ElfW(Addr) base;
    const ElfW(Dyn) *dynamic;
};

static int find_module(struct dl_phdr_info *info, size_t size, void *arg)
{
    struct module_info *m = arg;
    size_t len = info->dlpi_name ? strlen(info->dlpi_name) : 0;
    int i;

    (void)size;
    if (len < strlen(MODULE) || strcmp(info->dlpi_name + len - strlen(MODULE), MODULE))
        return 0;

    m->base = info->dlpi_addr;
    for (i = 0; i < info->dlpi_phnum; i++)
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC)
            m->dynamic = (const ElfW(Dyn) *)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
    return 1;
}

/* The PLT slot of memcpy() in the module */
static ElfW(Addr) *find_slot(const struct module_info *m)
{
    const ElfW(Rel) *rel = NULL;
    const ElfW(Sym) *symtab = NULL;
    const char *strtab = NULL;
    size_t relsz = 0, i;
    const ElfW(Dyn) *d;

    for (d = m->dynamic; d->d_tag != DT_NULL; d++) {
        switch (d->d_tag) {
        case DT_JMPREL:
            rel = (const ElfW(Rel) *)(m->base + d->d_un.d_ptr);
            break;
        case DT_PLTRELSZ:
            relsz = d->d_un.d_val;
            break;
        case DT_SYMTAB:
            symtab = (const ElfW(Sym) *)(m->base + d->d_un.d_ptr);
            break;
        case DT_STRTAB:
            strtab = (const char *)(m->base + d->d_un.d_ptr);
            break;
        }
    }
    if (!rel || !symtab || !strtab)
        return NULL;

    for (i = 0; i < relsz / sizeof(*rel); i++) {
        if (ELF32_R_TYPE(rel[i].r_info) != R_ARM_JUMP_SLOT)
            continue;
        if (!strcmp(strtab + symtab[ELF32_R_SYM(rel[i].r_info)].st_name, "memcpy"))
            return (ElfW(Addr) *)(m->base + rel[i].r_offset);
    }
    return NULL;
}

__attribute__((constructor)) static void faceproc_shim_init(void)
{
    struct module_info m = { 0, NULL };
    long page_size = sysconf(_SC_PAGESIZE);
    ElfW(Addr) *slot, page;

    if (!dl_iterate_phdr(find_module, &m) || !m.dynamic) {
        ALOGE("%s not loaded", MODULE_NAME);
        return;
    }
    slot = find_slot(&m);
    if (!slot) {
        ALOGE("%s does not call memcpy", MODULE_NAME);
        return;
    }

    /* The slot is in the part made read only after relocation */
    page = (ElfW(Addr))slot & ~(page_size - 1);
    if (mprotect((void *)page, page_size, PROT_READ | PROT_WRITE)) {
        ALOGE("could not make the PLT slot writable");
        return;
    }
    orig_memcpy = (void *(*)(void *, const void *, size_t))*slot;
    *slot = (ElfW(Addr))safe_memcpy;
    mprotect((void *)page, page_size, PROT_READ);
    ALOGI("hooked memcpy");
}
