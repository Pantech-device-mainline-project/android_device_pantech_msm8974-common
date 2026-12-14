/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "cas.h"

#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <algorithm>
#include <mutex>
#include <string>

#include "common.h"

namespace tdmb {

/* The values and the call order are those of the Samsung libdmbMW.so. */
enum {
	SXC_MSG_PSI_CAT_UPDATE = 110,
	SXC_MSG_PSI_SERVICE_START = 112,
	SXC_MSG_PSI_PMT_UPDATE = 113,
	SXC_MSG_PSI_SERVICE_STOP = 114,
};
enum { SXC_SCARD_IN = 0, SXC_SCARD_OUT = 1, SXC_SCARD_LOGIN = 3 };

static const size_t kTs = 188;
/* libSmartXessPort's SXPLI_GetStoragePath() returns this one */
static const char kStorage[] = "/data/.cas/";
/* The GOT slot of SXPLI_GetStoragePath in libSmartXess.so (G960N) */
static const uintptr_t kStorageSlot = 0x2af88;

static std::mutex g_storageLock;
static std::string g_storage = kStorage;

void TsCas::setStorage(const char *dir)
{
	std::lock_guard<std::mutex> l(g_storageLock);
	g_storage = dir;
	if (g_storage.empty() || g_storage.back() != '/')
		g_storage += '/';
}

/* int SXPLI_GetStoragePath(char *buf, unsigned *len, unsigned size): 1 if done */
int TsCas::storagePath(char *buf, unsigned *len, unsigned size)
{
	std::lock_guard<std::mutex> l(g_storageLock);
	if (g_storage.size() >= size)
		return 0;
	memcpy(buf, g_storage.c_str(), g_storage.size() + 1);
	*len = g_storage.size();
	return 1;
}

/*
 * The storage path is fixed in libSmartXessPort, so point the import of
 * libSmartXess at storagePath(). The slot is checked to hold the Port
 * function first, so another build of the library is left alone.
 */
bool TsCas::redirectStorage()
{
	void *orig = dlsym(port_, "SXPLI_GetStoragePath");
	Dl_info info;
	if (!orig || !dladdr((void *)init_, &info) || !info.dli_fbase)
		return false;
	void **slot = (void **)((uintptr_t)info.dli_fbase + kStorageSlot);
	if (*slot != orig) {
		LOGW("CAS: unknown libSmartXess, storage stays %s", kStorage);
		return false;
	}
	long pg = sysconf(_SC_PAGESIZE);
	void *page = (void *)((uintptr_t)slot & ~(uintptr_t)(pg - 1));
	if (mprotect(page, pg, PROT_READ | PROT_WRITE)) {
		LOGW("CAS: mprotect: %s", strerror(errno));
		return false;
	}
	*slot = (void *)storagePath;
	mprotect(page, pg, PROT_READ);
	return true;
}

void TsCas::notify(uint16_t msg, uint8_t *data, uint16_t len)
{
	char hex[3 * 16 + 1] = "";
	for (int i = 0; data && i < len && i < 16; i++)
		snprintf(hex + 3 * i, 4, " %02x", data[i]);
	LOGI("CAS: notify %u, %u bytes:%s", msg, len, hex);
}

bool TsCas::init()
{
	if (tried_)
		return inited_;
	tried_ = true;

	port_ = dlopen("libSmartXessPort.so", RTLD_NOW | RTLD_GLOBAL);
	lib_ = port_ ? dlopen("libSmartXess.so", RTLD_NOW) : nullptr;
	if (!lib_) {
		LOGW("CAS: no SmartXess client: %s", dlerror());
		return false;
	}
	init_ = (decltype(init_))dlsym(lib_, "SXCF_Init");
	exit_ = (decltype(exit_))dlsym(lib_, "SXCF_Exit");
	register_ = (decltype(register_))dlsym(lib_, "SXCF_NotificationRegister");
	scard_ = (decltype(scard_))dlsym(lib_, "SXCF_ScardHandler");
	command_ = (decltype(command_))dlsym(lib_, "SXCF_SendCommand");
	casTs_ = (decltype(casTs_))dlsym(lib_, "SXCF_CasTS");
	descramble_ = (decltype(descramble_))dlsym(lib_, "SXCF_DescrambleTS");
	if (!init_ || !exit_ || !register_ || !scard_ || !command_ || !casTs_ || !descramble_) {
		LOGW("CAS: symbols missing");
		return false;
	}

	std::string dir;
	{
		std::lock_guard<std::mutex> l(g_storageLock);
		dir = g_storage;
	}
	if (dir != kStorage && !redirectStorage())
		dir = kStorage;
	mkdir(dir.c_str(), 0700);
	LOGI("CAS: storage %s", dir.c_str());

	/* debug.tdmb.caslog: the trace of the client in the log, up to this level (3: all) */
	char v[PROP_VALUE_MAX] = "";
	int *level = (int *)dlsym(port_, "g_debug_level");
	if (level && __system_property_get("debug.tdmb.caslog", v) > 0)
		*level = atoi(v);

	register_(notify);
	int ret = init_(3);
	if (ret) {
		LOGW("CAS: SXCF_Init: %d", ret);
		return false;
	}
	inited_ = true;
	/*
	 * The card is a virtual one inside the client. The ECM task runs the
	 * scard messages in order, so:
	 *   SCARD_IN   sets the card-present flag (a login is refused with
	 *              0x8105 without it) and opens the applet - but this first
	 *              open runs before the login and fails (0x8001);
	 *   SCARD_LOGIN signs the card in;
	 *   SCARD_IN   opens the applet again, now after the login: it succeeds
	 *              and clears the 0x8001 error so the PSI commands are taken.
	 */
	int in1 = scard_(0, SXC_SCARD_IN, nullptr, 0);
	ret = scard_(0, SXC_SCARD_LOGIN, nullptr, 0);
	int in2 = scard_(0, SXC_SCARD_IN, nullptr, 0);
	LOGI("CAS: started, scard in %d login %d reopen %d", in1, ret, in2);
	return true;
}

TsCas::~TsCas()
{
	if (!inited_)
		return;
	if (started_)
		send(SXC_MSG_PSI_SERVICE_STOP, pmt_);
	scard_(0, SXC_SCARD_OUT, nullptr, 0);
	exit_();
}

/* SXCF_SendCommand() free()s the data it is given. */
int TsCas::send(int type, const std::vector<uint8_t> &data)
{
	uint8_t *copy = (uint8_t *)malloc(data.size() ? data.size() : 1);
	if (!copy)
		return -1;
	memcpy(copy, data.data(), data.size());
	int ret = command_(type, copy, (int)data.size());
	if (ret != lastRet_ || ret == 0)
		LOGI("CAS: command %d, %zu bytes: %d", type, data.size(), ret);
	lastRet_ = ret;
	return ret;
}

/* Appends the CA_descriptors (2.6.16) of a descriptor loop; returns how many. */
static int caDescriptors(const uint8_t *p, size_t n, std::vector<uint8_t> *out, std::vector<int> *pids)
{
	int count = 0;
	for (size_t o = 0; o + 2 <= n;) {
		size_t len = p[o + 1];
		if (o + 2 + len > n)
			break;
		if (p[o] == 0x09 && len >= 4) {
			out->insert(out->end(), p + o, p + o + 2 + len);
			pids->push_back(rd16(p + o + 4) & 0x1FFF);
			count++;
		}
		o += 2 + len;
	}
	return count;
}

/*
 * CAT_UPDATE: length(16) of what follows, 0(16), the number of CA_descriptors,
 * the descriptors.
 */
void TsCas::onCat(const uint8_t *sec, size_t n)
{
	if (n < 12)
		return;
	std::vector<uint8_t> d(5), descs;
	std::vector<int> pids;
	int count = caDescriptors(sec + 8, n - 12, &descs, &pids);
	if (!count)
		return;
	d[0] = (uint8_t)((descs.size() + 3) >> 8);
	d[1] = (uint8_t)(descs.size() + 3);
	d[4] = (uint8_t)count;
	d.insert(d.end(), descs.begin(), descs.end());
	if (d == cat_ || !init())
		return;
	if (send(SXC_MSG_PSI_CAT_UPDATE, d) == 0) {
		cat_ = d;
		caPids_.insert(caPids_.end(), pids.begin(), pids.end());
	}
}

/*
 * SERVICE_START / PMT_UPDATE: length(16) of what follows, 0(16), service
 * id(16), the number of CA_descriptors of the program and these, the number
 * of elementary streams, and for each one with CA_descriptors: PID(16), 0,
 * their number and the descriptors.
 */
void TsCas::onPmt(const uint8_t *sec, size_t n)
{
	if (n < 16)
		return;
	size_t end = n - 4, piLen = rd16(sec + 10) & 0x0FFF, off = 12;
	if (off + piLen > end)
		return;
	std::vector<uint8_t> d(7), descs;
	std::vector<int> pids;
	int total = caDescriptors(sec + off, piLen, &descs, &pids);
	d[4] = sec[3];		/* program_number: only a label for the client */
	d[5] = sec[4];
	d[6] = (uint8_t)total;
	d.insert(d.end(), descs.begin(), descs.end());
	size_t countAt = d.size();
	d.push_back(0);
	off += piLen;
	int streams = 0;
	while (off + 5 <= end) {
		size_t esLen = rd16(sec + off + 3) & 0x0FFF;
		if (off + 5 + esLen > end)
			break;
		descs.clear();
		int count = caDescriptors(sec + off + 5, esLen, &descs, &pids);
		if (count) {
			d.push_back(sec[off + 1] & 0x1F);
			d.push_back(sec[off + 2]);
			d.push_back(0);
			d.push_back((uint8_t)count);
			d.insert(d.end(), descs.begin(), descs.end());
		}
		total += count;
		streams++;
		off += 5 + esLen;
	}
	if (!total)
		return;
	d[countAt] = (uint8_t)streams;
	d[0] = (uint8_t)((d.size() - 2) >> 8);
	d[1] = (uint8_t)(d.size() - 2);
	if (d == pmt_ || !init())
		return;
	if (send(started_ ? SXC_MSG_PSI_PMT_UPDATE : SXC_MSG_PSI_SERVICE_START, d) == 0) {
		pmt_ = d;
		started_ = true;
		caPids_.insert(caPids_.end(), pids.begin(), pids.end());
	}
}

bool TsCas::packet(uint8_t *pkt)
{
	int pid = (pkt[1] & 0x1F) << 8 | pkt[2];
	uint8_t tmp[kTs];
	if (inited_ && std::find(caPids_.begin(), caPids_.end(), pid) != caPids_.end()) {
		memcpy(tmp, pkt, kTs);
		casTs_(tmp);
		return true;
	}
	if (!(pkt[3] & 0xC0))	/* transport_scrambling_control */
		return true;
	if (!started_)
		return false;
	memcpy(tmp, pkt, kTs);
	int ret = descramble_(tmp, pkt, kTs);
	if (ret) {
		if (!(failed_++ % 1000))
			LOGW("CAS: descramble: %d (%u packets)", ret, failed_);
		return false;
	}
	pkt[3] &= 0x3F;
	return true;
}

} // namespace tdmb
