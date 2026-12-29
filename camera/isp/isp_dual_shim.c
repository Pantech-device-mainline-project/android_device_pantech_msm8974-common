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
 * Let the hammerhead ISP module run a stream on both VFEs.
 *
 * Above the pixel clock of one VFE the module splits the frame into two
 * overlapping stripes, one for each VFE. The hammerhead never needed that,
 * and two things break:
 *
 * - The module gives each VFE the columns of the focus (BF) statistics grid
 *   that fall into its stripe. It needs a column boundary inside the overlap
 *   for that, and refuses to start the stream otherwise. The region the
 *   focus module asks for, the middle half of the frame in five columns, has
 *   none there. Move the region sideways by the least that puts one there,
 *   before the module configures the statistics.
 *
 * - Each VFE has a thread that handles its start of frame, and both work on
 *   the lists of frame numbers, parameters and metadata of the channel at
 *   the same time, which corrupts them, as does clearing them at stream off
 *   meanwhile. Run the functions that use the lists one at a time. Except
 *   where the start of frame is passed on to the other modules: the CPP
 *   module takes its lock there, and a CPP thread holding that lock asks for
 *   a frame number from the lists, so the two would wait for each other, and
 *   the camera stop for good at the next stream off. Pass those on one at a
 *   time too, as the CPP module loses track of its frames otherwise, but
 *   without holding the lists.
 *
 * - Both threads pass the start of frame on to the session. It expects two
 *   of them for each frame of a split stream, and sends the metadata and the
 *   start of frame to the other modules on every second one. But it takes
 *   the next parameters off its queue on each one, so two for a frame, and
 *   the frame the first asks for is never made: it applies the requests of
 *   the camera HAL to the frames to make, and loses one of two that come
 *   close together. The HAL keeps waiting for those frames, so it can never
 *   finish its requests, and does when the camera stops repeating them,
 *   after a picture. Take the parameters off the queue on the first start of
 *   each frame of a session only; the kernel gives both VFEs the same frame
 *   numbers.
 *
 * And more for the RAW stream, which bypasses the pixel pipeline (RDI):
 *
 * - The module shares the port to the statistics module between the streams of
 *   a session whose input is the same, down to whether it goes through the
 *   pixel pipeline. So a RAW stream and any other get a port each, but the
 *   statistics module takes one port only, and the second stream could not be
 *   linked. Give it the port the session has.
 *
 * - The camera HAL hands over a buffer with each request, so there is none
 *   when the stream starts, nor for the frames nobody asked for. For the raw
 *   formats of the pixel pipeline the module has the kernel write those to a
 *   buffer of its own, but not for these. Have it do the same.
 *
 * - The interface module, which routes the sensor to the VFEs, has one port
 *   for all streams of a sensor, and sets up the route of the first stream to
 *   start only. That is enough for the streams of the pixel pipeline, but the
 *   RAW stream has a route of its own, and got no frames. Start and stop that
 *   one apart from the others.
 *
 * - The number of the RDI is taken from the part of the mask that is for the
 *   second VFE if the session uses both, even when the RDI is one of the
 *   first. Look at the part that is set.
 *
 * Load as a shim of the module. It and the interface module, which needs it
 * and so is there as well, call these functions through their own PLT, so
 * point those slots at wrappers.
 */

#define LOG_TAG "isp_dual_shim"

#include <elf.h>
#include <link.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <log/log.h>

enum {
    ISP,
    IFACE,
    NUM_MODULES,
    OTHER = NUM_MODULES,
};

static const char *const module_names[NUM_MODULES] = {
    [ISP] = "libmmcamera2_isp_modules.so",
    [IFACE] = "libmmcamera2_iface_modules.so",
};

/* The action function bf_stats_open returns, in the M4B30X module */
#define BF_ACTION_OFFSET 0x2ea65

/* bf_stats_open returns a table of functions, with the action at */
#define OPS_ACTION 3

/* The action that configures the statistics */
#define ACTION_CONFIG 2

/* Fields of the parameters the action gets */
#define P_SPLIT 160 /* first pixel of the stripe of the right VFE */
#define P_DUAL 668
#define P_OVERLAP 672 /* the left stripe ends this far after P_SPLIT */
#define P_BF_H_NUM 1400
#define P_BF_LEFT 1408
#define P_BF_WIDTH 1416

/* The offset of the grid in a stripe must be above this */
#define MIN_OFFSET 7

/*
 * Any of the hooked functions. The wrappers pass on the four argument
 * registers and the first four words of arguments on the stack, and return
 * both result registers.
 */
typedef uint64_t (*func_t)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
        uint32_t, uint32_t);

static ElfW(Addr) module_base;
static int (*orig_bf_action)(void *, uint32_t, void *, void *);

static pthread_mutex_t list_lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static __thread int list_lock_depth;
static pthread_mutex_t broadcast_lock = PTHREAD_MUTEX_INITIALIZER;

static void lock_lists(void)
{
    pthread_mutex_lock(&list_lock);
    list_lock_depth++;
}

static void unlock_lists(void)
{
    list_lock_depth--;
    pthread_mutex_unlock(&list_lock);
}

static int32_t param(const uint8_t *p, int off)
{
    int32_t v;

    memcpy(&v, p + off, sizeof(v));
    return v;
}

/*
 * The checks the module makes, for a grid of n columns of width w starting
 * at x: split it at the last boundary within the left stripe, and see that
 * both parts fit their stripes.
 */
static int grid_fits(int32_t x, int32_t w, int32_t n, int32_t split, int32_t overlap)
{
    int32_t left_end = split + overlap;
    int32_t frame_end = 2 * split + overlap;
    int32_t end = x + n * w;
    int32_t last = end < left_end ? end : left_end;
    int32_t n_left;

    if (x <= MIN_OFFSET || end >= frame_end)
        return 0;

    n_left = last > x ? (last - x) / w : 0;
    if (n_left == n)
        return end < left_end;
    if (x + n_left * w - split <= MIN_OFFSET)
        return 0;
    return n_left == 0 || x + n_left * w < left_end;
}

static void fit_bf_region(uint8_t *p)
{
    int32_t split = param(p, P_SPLIT);
    int32_t overlap = param(p, P_OVERLAP);
    int32_t n = param(p, P_BF_H_NUM);
    int32_t left = param(p, P_BF_LEFT);
    int32_t x, w, d;

    if (!param(p, P_DUAL) || n <= 0 || split <= 0 || overlap <= 0)
        return;

    /* The register values the module makes of the region */
    x = (left + 8) & 0x1ffe;
    w = (param(p, P_BF_WIDTH) / n) & ~1;
    if (w <= 0 || grid_fits(x, w, n, split, overlap))
        return;

    for (d = 2; d <= w; d += 2) {
        if (grid_fits(x + d, w, n, split, overlap))
            break;
        if (grid_fits(x - d, w, n, split, overlap)) {
            d = -d;
            break;
        }
    }
    if (d > w) {
        ALOGE("no place for %d columns of %d at %d", n, w, x);
        return;
    }

    left += d;
    memcpy(p + P_BF_LEFT, &left, sizeof(left));
    ALOGI("moved %d columns of %d by %d to %d for the stripes at %d+%d", n, w, d, left, split,
            overlap);
}

static int bf_action(void *ctx, uint32_t action, void *params, void *arg)
{
    if (action == ACTION_CONFIG && params)
        fit_bf_region(params);
    return orig_bf_action(ctx, action, params, arg);
}

enum {
    BF_STATS_OPEN,
    NOTIFY_SOF,
    BROADCAST_SOF,
    BROADCAST_PARM,
    BROADCAST_ZOOM_CROP,
    GET_FRAME_NUMBER,
    SET_SUPER_PARAM,
    STORE_NEW_PARM,
    REPORT_STORED_PARAM,
    STORE_NEW_META,
    REPORT_STORED_META,
    CLEAR_SESSION_DATA,
    QUEUE_POP_HEAD,
    GET_MATCHED_SRC_PORT,
    SELECT_PIPELINE_STREAMS,
    INTERFACE_NUM,
    IFACE_INTERFACE_NUM,
    IFACE_FIND_STREAM,
    IFACE_STREAMON,
    IFACE_STREAMOFF,
    NUM_HOOKS,
};

static func_t orig[NUM_HOOKS];

static void *bf_stats_open(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e,
        uint32_t f, uint32_t g, uint32_t h)
{
    void **ops = (void **)(uintptr_t)orig[BF_STATS_OPEN](a, b, c, d, e, f, g, h);
    void *action;

    if (!ops)
        return ops;

    action = ops[OPS_ACTION];
    if ((ElfW(Addr))action != module_base + BF_ACTION_OFFSET) {
        ALOGE("unknown BF action %p, not hooking it", action);
        return ops;
    }
    orig_bf_action = action;
    ops[OPS_ACTION] = (void *)bf_action;
    return ops;
}

#define LOCKED(name, hook)                                                                   \
    static uint64_t name(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e,       \
            uint32_t f, uint32_t g, uint32_t h)                                            \
    {                                                                                      \
        uint64_t ret;                                                                      \
                                                                                           \
        lock_lists();                                                                      \
        ret = orig[hook](a, b, c, d, e, f, g, h);                                          \
        unlock_lists();                                                                    \
        return ret;                                                                        \
    }

/* The event notify_sof gets: the session and a pointer to the frame number */
#define SOF_SESSION 0
#define SOF_FRAME 3
#define MAX_SESSIONS 4
#define SOF_RESTART 30

static struct {
    uint32_t session;
    uint32_t frame;
} last_sof[MAX_SESSIONS];

/* Whether this start of frame was passed on already, and note it if not */
static int seen_sof(uint32_t session, uint32_t frame)
{
    int i, free_slot = -1;

    for (i = 0; i < MAX_SESSIONS; i++) {
        if (last_sof[i].session == session) {
            /*
             * The thread of one VFE can fall behind the other by a frame, so
             * a start of frame older than the last is one passed on already.
             * One far older is from a stream started again.
             */
            if (frame <= last_sof[i].frame && last_sof[i].frame - frame < SOF_RESTART)
                return 1;
            last_sof[i].frame = frame;
            return 0;
        }
        if (!last_sof[i].session && free_slot < 0)
            free_slot = i;
    }
    if (free_slot < 0)
        free_slot = session % MAX_SESSIONS;
    last_sof[free_slot].session = session;
    last_sof[free_slot].frame = frame;
    return 0;
}

/*
 * Set while notify_sof handles a start of frame passed on already. Its first
 * call of mct_queue_pop_head, before any other, takes the parameters.
 */
static __thread int skip_pop;

static uint64_t notify_sof(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e,
        uint32_t f, uint32_t g, uint32_t h)
{
    const uint32_t *ev = (const uint32_t *)(uintptr_t)b;
    uint64_t ret;

    lock_lists();
    skip_pop = ev && ev[SOF_FRAME] &&
            seen_sof(ev[SOF_SESSION], *(const uint32_t *)(uintptr_t)ev[SOF_FRAME]);
    ret = orig[NOTIFY_SOF](a, b, c, d, e, f, g, h);
    skip_pop = 0;
    unlock_lists();
    return ret;
}

/* Pass something on to the other modules without holding the lists */
#define UNLOCKED(name, hook)                                                                 \
    static uint64_t name(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e,       \
            uint32_t f, uint32_t g, uint32_t h)                                            \
    {                                                                                      \
        int depth = list_lock_depth, i;                                                    \
        uint64_t ret;                                                                      \
                                                                                           \
        for (i = 0; i < depth; i++)                                                        \
            unlock_lists();                                                                \
        pthread_mutex_lock(&broadcast_lock);                                               \
        ret = orig[hook](a, b, c, d, e, f, g, h);                                          \
        pthread_mutex_unlock(&broadcast_lock);                                             \
        for (i = 0; i < depth; i++)                                                        \
            lock_lists();                                                                  \
        return ret;                                                                        \
    }

UNLOCKED(broadcast_sof, BROADCAST_SOF)
UNLOCKED(broadcast_parm, BROADCAST_PARM)
UNLOCKED(broadcast_zoom_crop, BROADCAST_ZOOM_CROP)

static uint64_t queue_pop_head(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e,
        uint32_t f, uint32_t g, uint32_t h)
{
    if (skip_pop) {
        skip_pop = 0;
        return 0;
    }
    return orig[QUEUE_POP_HEAD](a, b, c, d, e, f, g, h);
}

/* isp_util_find_session in the M4B30X module */
#define FIND_SESSION_OFFSET 0x38ac9

/* The streams of a session, and the fields of one */
#define SESSION_STREAMS 4
#define STREAM_SIZE 0x71c
#define MAX_STREAMS 8
#define S_SESSION 0x8
#define S_STATS_PORT 0x6f8

/* A port, and what the module keeps for it */
#define PORT_TYPE 0x24
#define PORT_PRIVATE 0x3c
#define PORT_TYPE_STATS 1
#define PP_IN_USE 0x4
#define PP_SESSION 0x8

static uint64_t get_matched_src_port(uint32_t isp, uint32_t type, uint32_t sink, uint32_t stream,
        uint32_t e, uint32_t f, uint32_t g, uint32_t h)
{
    uint64_t ret = orig[GET_MATCHED_SRC_PORT](isp, type, sink, stream, e, f, g, h);
    uint32_t id;
    const uint8_t *session, *s;
    int i;

    if ((uint32_t)ret || type != PORT_TYPE_STATS)
        return ret;

    id = param((const uint8_t *)(uintptr_t)stream, S_SESSION);
    session = ((const uint8_t *(*)(uint32_t, uint32_t))(module_base + FIND_SESSION_OFFSET))(
            isp, id);
    if (!session)
        return ret;

    for (i = 0, s = session + SESSION_STREAMS; i < MAX_STREAMS; i++, s += STREAM_SIZE) {
        const uint8_t *port = (const uint8_t *)(uintptr_t)param(s, S_STATS_PORT);
        const uint8_t *priv;

        if (!port || param(port, PORT_TYPE) != PORT_TYPE_STATS)
            continue;
        priv = (const uint8_t *)(uintptr_t)param(port, PORT_PRIVATE);
        if (priv && param(priv, PP_IN_USE) && (uint32_t)param(priv, PP_SESSION) == id)
            return (uintptr_t)priv;
    }
    return ret;
}

/* The channels of a session, and the fields of one */
#define SESSION_CHANNELS 0x38e4
#define CHANNEL_SIZE 0x734
#define MAX_CHANNELS 8
#define C_SINK_PORT 0x6f4
#define C_NATIVE_BUFS 0x700
#define C_SCRATCH_BUF 0x704

/* Whether the input of a sink port goes through the pixel pipeline */
#define PP_USE_PIX 0x3c

static uint64_t select_pipeline_streams(uint32_t isp, uint32_t session, uint32_t c, uint32_t d,
        uint32_t e, uint32_t f, uint32_t g, uint32_t h)
{
    uint64_t ret = orig[SELECT_PIPELINE_STREAMS](isp, session, c, d, e, f, g, h);
    uint8_t *ch = (uint8_t *)(uintptr_t)session + SESSION_CHANNELS;
    const int32_t scratch = 1;
    int i;

    for (i = 0; i < MAX_CHANNELS; i++, ch += CHANNEL_SIZE) {
        const uint8_t *port = (const uint8_t *)(uintptr_t)param(ch, C_SINK_PORT);
        const uint8_t *priv = port ? (const uint8_t *)(uintptr_t)param(port, PORT_PRIVATE) : NULL;

        if (priv && !priv[PP_USE_PIX] && !param(ch, C_NATIVE_BUFS))
            memcpy(ch + C_SCRATCH_BUF, &scratch, sizeof(scratch));
    }
    return ret;
}

static uint64_t interface_num(uint32_t mask, uint32_t vfe_mask, uint32_t c, uint32_t d,
        uint32_t e, uint32_t f, uint32_t g, uint32_t h)
{
    if (!(mask >> 16))
        vfe_mask &= ~2;
    return orig[INTERFACE_NUM](mask, vfe_mask, c, d, e, f, g, h);
}

/* The fields of a stream of the interface module */
#define IS_SINK_PORT 0x670
#define IS_USE_PIX 0x684
#define IS_SPLIT 0x690

/* What it keeps for a port */
#define IP_STATE 0x8
#define IP_STREAMS 0x10

#define MAX_IFACE_STREAMS 8

static uint8_t *iface_rdi_port(uint32_t session, uint32_t id)
{
    uint8_t *s = (uint8_t *)(uintptr_t)orig[IFACE_FIND_STREAM](session, id, 0, 0, 0, 0, 0, 0);
    const uint8_t *port;

    if (!s || s[IS_USE_PIX])
        return NULL;
    /* There is nothing to crop before the pixel pipeline */
    memset(s + IS_SPLIT, 0, sizeof(int32_t));
    port = (const uint8_t *)(uintptr_t)param(s, IS_SINK_PORT);
    return port ? (uint8_t *)(uintptr_t)param(port, PORT_PRIVATE) : NULL;
}

/*
 * Start or stop streams: the RDI ones one by one as if they were alone on the
 * port, the others together.
 */
static int32_t iface_stream(int on, uint32_t iface, uint32_t session, uint32_t info, uint32_t num,
        const uint32_t *ids)
{
    uint32_t pix[MAX_IFACE_STREAMS], n = 0, i;
    int32_t ret = 0, rc;

    for (i = 0; i < num && i < MAX_IFACE_STREAMS; i++) {
        uint8_t *port = iface_rdi_port(session, ids[i]);
        int32_t streams, state;
        const int32_t alone = !on;

        if (!port) {
            pix[n++] = ids[i];
            continue;
        }
        streams = param(port, IP_STREAMS);
        state = param(port, IP_STATE);
        memcpy(port + IP_STREAMS, &alone, sizeof(alone));
        if (on)
            rc = orig[IFACE_STREAMON](iface, session, info, 1, (uintptr_t)&ids[i], 0, 0, 0);
        else
            rc = orig[IFACE_STREAMOFF](iface, session, 1, (uintptr_t)&ids[i], 0, 0, 0, 0);
        memcpy(port + IP_STREAMS, &streams, sizeof(streams));
        if (!on && streams > 0)
            memcpy(port + IP_STATE, &state, sizeof(state));
        if (rc)
            ret = rc;
    }
    if (n) {
        if (on)
            rc = orig[IFACE_STREAMON](iface, session, info, n, (uintptr_t)pix, 0, 0, 0);
        else
            rc = orig[IFACE_STREAMOFF](iface, session, n, (uintptr_t)pix, 0, 0, 0, 0);
        if (rc)
            ret = rc;
    }
    return ret;
}

static uint64_t iface_streamon(uint32_t iface, uint32_t session, uint32_t info, uint32_t num,
        uint32_t ids, uint32_t f, uint32_t g, uint32_t h)
{
    (void)f;
    (void)g;
    (void)h;
    return (uint32_t)iface_stream(1, iface, session, info, num, (const uint32_t *)(uintptr_t)ids);
}

static uint64_t iface_streamoff(uint32_t iface, uint32_t session, uint32_t num, uint32_t ids,
        uint32_t e, uint32_t f, uint32_t g, uint32_t h)
{
    (void)e;
    (void)f;
    (void)g;
    (void)h;
    return (uint32_t)iface_stream(0, iface, session, 0, num, (const uint32_t *)(uintptr_t)ids);
}

LOCKED(get_frame_number, GET_FRAME_NUMBER)
LOCKED(set_super_param, SET_SUPER_PARAM)
LOCKED(store_new_parm, STORE_NEW_PARM)
LOCKED(report_stored_param, REPORT_STORED_PARAM)
LOCKED(store_new_meta, STORE_NEW_META)
LOCKED(report_stored_meta, REPORT_STORED_META)
LOCKED(clear_session_data, CLEAR_SESSION_DATA)

static const struct {
    int caller;
    int owner;
    const char *name;
    ElfW(Addr) offset; /* where the slot points in its owner */
    void *wrapper;
} hooks[NUM_HOOKS] = {
    [BF_STATS_OPEN] = { ISP, ISP, "bf_stats_open", 0x2ee65, bf_stats_open },
    [NOTIFY_SOF] = { ISP, ISP, "isp_ch_util_hw_notify_sof", 0x37735, notify_sof },
    [BROADCAST_SOF] = { ISP, ISP, "isp_util_broadcast_sof_msg_to_modules", 0x38b43,
            broadcast_sof },
    [BROADCAST_PARM] = { ISP, ISP, "isp_util_broadcast_parm_msg_to_modules", 0x38bb5,
            broadcast_parm },
    [BROADCAST_ZOOM_CROP] = { ISP, ISP, "isp_util_broadcast_zoom_crop", 0x3a979,
            broadcast_zoom_crop },
    [GET_FRAME_NUMBER] = { ISP, ISP, "isp_ch_get_frame_number", 0x3707d, get_frame_number },
    [SET_SUPER_PARAM] = { ISP, ISP, "isp_set_super_param", 0x33655, set_super_param },
    [STORE_NEW_PARM] = { ISP, ISP, "isp_ch_util_store_new_parm", 0x37125, store_new_parm },
    [REPORT_STORED_PARAM] = { ISP, ISP, "isp_ch_util_report_stored_param", 0x371e5,
            report_stored_param },
    [STORE_NEW_META] = { ISP, ISP, "isp_ch_util_store_new_meta", 0x3726d, store_new_meta },
    [REPORT_STORED_META] = { ISP, ISP, "isp_ch_util_report_stored_meta", 0x37345,
            report_stored_meta },
    [CLEAR_SESSION_DATA] = { ISP, ISP, "isp_clear_session_data", 0x3224d, clear_session_data },
    /* in another library, not checked */
    [QUEUE_POP_HEAD] = { ISP, OTHER, "mct_queue_pop_head", 0, queue_pop_head },
    [GET_MATCHED_SRC_PORT] = { ISP, ISP, "isp_util_get_matched_src_port", 0x38f25,
            get_matched_src_port },
    [SELECT_PIPELINE_STREAMS] = { ISP, ISP, "isp_util_select_pipeline_streams", 0x39149,
            select_pipeline_streams },
    [INTERFACE_NUM] = { ISP, ISP, "isp_interface_mask_to_interface_num", 0x37f81, interface_num },
    [IFACE_INTERFACE_NUM] = { IFACE, ISP, "isp_interface_mask_to_interface_num", 0x37f81,
            interface_num },
    /* only called */
    [IFACE_FIND_STREAM] = { IFACE, IFACE, "ispif_util_find_stream_in_session", 0x2a4f, NULL },
    [IFACE_STREAMON] = { IFACE, IFACE, "ispif_proc_streamon", 0x1dd1, iface_streamon },
    [IFACE_STREAMOFF] = { IFACE, IFACE, "ispif_proc_streamoff", 0x22c5, iface_streamoff },
};

struct module_info {
    ElfW(Addr) base;
    const ElfW(Dyn) *dynamic;
};

static int find_modules(struct dl_phdr_info *info, size_t size, void *arg)
{
    const char *name = info->dlpi_name ? strrchr(info->dlpi_name, '/') : NULL;
    struct module_info *m = arg;
    int i, j;

    (void)size;
    if (!name)
        return 0;
    for (i = 0; i < NUM_MODULES; i++) {
        if (strcmp(name + 1, module_names[i]))
            continue;
        m[i].base = info->dlpi_addr;
        for (j = 0; j < info->dlpi_phnum; j++)
            if (info->dlpi_phdr[j].p_type == PT_DYNAMIC)
                m[i].dynamic =
                        (const ElfW(Dyn) *)(info->dlpi_addr + info->dlpi_phdr[j].p_vaddr);
    }
    return 0;
}

/* The PLT slots a module has for the hooked functions */
static int find_plt_slots(int module, const struct module_info *m, ElfW(Addr) *slots[NUM_HOOKS])
{
    const ElfW(Rel) *rel = NULL;
    const ElfW(Sym) *symtab = NULL;
    const char *strtab = NULL;
    size_t relsz = 0, i;
    const ElfW(Dyn) *d;
    int h;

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
        return -1;

    for (i = 0; i < relsz / sizeof(*rel); i++) {
        const char *name;

        if (ELF32_R_TYPE(rel[i].r_info) != R_ARM_JUMP_SLOT)
            continue;
        name = strtab + symtab[ELF32_R_SYM(rel[i].r_info)].st_name;
        for (h = 0; h < NUM_HOOKS; h++)
            if (hooks[h].caller == module && !strcmp(name, hooks[h].name))
                slots[h] = (ElfW(Addr) *)(m->base + rel[i].r_offset);
    }
    for (h = 0; h < NUM_HOOKS; h++) {
        if (hooks[h].caller == module && !slots[h]) {
            ALOGE("%s does not call %s", module_names[module], hooks[h].name);
            return -1;
        }
    }
    return 0;
}

/* The slots are in the part made read only after relocation */
static int protect_slots(int module, ElfW(Addr) *const slots[NUM_HOOKS], int prot)
{
    long page_size = sysconf(_SC_PAGESIZE);
    ElfW(Addr) first = ~(ElfW(Addr))0, last = 0;
    int h;

    for (h = 0; h < NUM_HOOKS; h++) {
        if (hooks[h].caller != module)
            continue;
        if ((ElfW(Addr))slots[h] < first)
            first = (ElfW(Addr))slots[h];
        if ((ElfW(Addr))slots[h] > last)
            last = (ElfW(Addr))slots[h];
    }
    first &= ~(page_size - 1);
    last = (last + sizeof(ElfW(Addr)) + page_size - 1) & ~(page_size - 1);
    return mprotect((void *)first, last - first, prot);
}

__attribute__((constructor)) static void isp_dual_shim_init(void)
{
    struct module_info m[NUM_MODULES] = { { 0, NULL } };
    ElfW(Addr) *slots[NUM_HOOKS] = { NULL };
    int i, h;

    dl_iterate_phdr(find_modules, m);
    for (i = 0; i < NUM_MODULES; i++) {
        if (!m[i].dynamic) {
            ALOGE("%s not loaded", module_names[i]);
            return;
        }
        if (find_plt_slots(i, &m[i], slots))
            return;
    }

    /* Make sure these are the modules the offsets were taken from */
    for (h = 0; h < NUM_HOOKS; h++) {
        if (hooks[h].owner != OTHER && *slots[h] != m[hooks[h].owner].base + hooks[h].offset) {
            ALOGE("unknown %s, not hooking it", module_names[hooks[h].owner]);
            return;
        }
    }

    for (i = 0; i < NUM_MODULES; i++) {
        if (protect_slots(i, slots, PROT_READ | PROT_WRITE)) {
            ALOGE("could not make the PLT slots writable");
            return;
        }
    }
    module_base = m[ISP].base;
    for (h = 0; h < NUM_HOOKS; h++)
        orig[h] = (func_t)*slots[h];
    for (h = 0; h < NUM_HOOKS; h++)
        if (hooks[h].wrapper)
            *slots[h] = (ElfW(Addr))hooks[h].wrapper;
    for (i = 0; i < NUM_MODULES; i++)
        protect_slots(i, slots, PROT_READ);
    ALOGI("hooked %d functions", NUM_HOOKS);
}
