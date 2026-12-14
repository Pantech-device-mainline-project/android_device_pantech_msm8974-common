/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "tuner.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "common.h"

namespace tdmb {

bool Tuner::open()
{
	if (fd_ >= 0)
		return true;
	fd_ = ::open("/dev/tdmb", O_RDWR | O_CLOEXEC);
	if (fd_ < 0) {
		LOGE("open /dev/tdmb: %s", strerror(errno));
		return false;
	}
	__u32 on = 1;
	int64_t t0 = nowUs();
	if (ioctl(fd_, FC8080_IOC_POWER, &on)) {
		LOGE("FC8080_IOC_POWER on: %s", strerror(errno));
		::close(fd_);
		fd_ = -1;
		return false;
	}
	LOGI("tuner powered on in %lld ms", (long long)(nowUs() - t0) / 1000);
	return true;
}

void Tuner::close()
{
	if (fd_ < 0)
		return;
	__u32 off = 0;
	ioctl(fd_, FC8080_IOC_STOP);
	if (ioctl(fd_, FC8080_IOC_POWER, &off))
		LOGW("FC8080_IOC_POWER off: %s", strerror(errno));
	::close(fd_);	/* closing powers off anyway */
	fd_ = -1;
}

bool Tuner::tune(uint32_t freqKhz, bool *locked)
{
	struct fc8080_tune t = {};
	t.freq_khz = freqKhz;
	*locked = false;
	if (fd_ < 0)
		return false;
	if (ioctl(fd_, FC8080_IOC_TUNE, &t)) {
		LOGE("FC8080_IOC_TUNE %u: %s", freqKhz, strerror(errno));
		return false;
	}
	*locked = t.locked != 0;
	return true;
}

bool Tuner::start(uint32_t freqKhz, int subchId, int type, int bitrateKbps)
{
	struct fc8080_service s = {};
	s.freq_khz = freqKhz;
	s.subch_id = (__u8)subchId;
	s.type = (__u8)type;
	s.bitrate = (__u16)bitrateKbps;
	if (fd_ < 0)
		return false;
	if (ioctl(fd_, FC8080_IOC_START, &s)) {
		LOGE("FC8080_IOC_START %u/%d/%d/%d: %s", freqKhz, subchId, type, bitrateKbps,
		     strerror(errno));
		return false;
	}
	return true;
}

void Tuner::stop()
{
	if (fd_ >= 0 && ioctl(fd_, FC8080_IOC_STOP))
		LOGW("FC8080_IOC_STOP: %s", strerror(errno));
}

bool Tuner::signal(struct fc8080_signal *s)
{
	memset(s, 0, sizeof(*s));
	if (fd_ < 0)
		return false;
	if (ioctl(fd_, FC8080_IOC_SIGNAL, s)) {
		LOGW("FC8080_IOC_SIGNAL: %s", strerror(errno));
		return false;
	}
	return true;
}

int Tuner::read(uint8_t *buf, size_t cap, int timeoutMs)
{
	if (fd_ < 0)
		return -1;
	struct pollfd p = { fd_, POLLIN, 0 };
	int r = poll(&p, 1, timeoutMs);
	if (r < 0)
		return errno == EINTR ? 0 : -1;
	if (r == 0)
		return 0;
	ssize_t n = ::read(fd_, buf, cap);
	if (n < 0) {
		if (errno == EINTR || errno == EAGAIN)
			return 0;
		LOGE("read /dev/tdmb: %s", strerror(errno));
		return -1;
	}
	return (int)n;
}

} // namespace tdmb
