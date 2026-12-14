/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "common.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>

namespace tdmb {

bool g_logToStderr = false;

void logPrint(int prio, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	if (g_logToStderr) {
		va_list ap2;
		va_copy(ap2, ap);
		vfprintf(stderr, fmt, ap2);
		fputc('\n', stderr);
		va_end(ap2);
	}
	__android_log_vprint(prio, "TdmbNative", fmt, ap);
	va_end(ap);
}

void sleepUntilUs(int64_t t)
{
	struct timespec ts;
	ts.tv_sec = t / 1000000;
	ts.tv_nsec = (t % 1000000) * 1000;
	while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr) == EINTR)
		;
}

uint16_t crc16Ccitt(const uint8_t *p, size_t n)
{
	uint16_t crc = 0xFFFF;
	while (n--) {
		crc ^= (uint16_t)(*p++ << 8);
		for (int i = 0; i < 8; i++)
			crc = (crc & 0x8000) ? (uint16_t)(crc << 1 ^ 0x1021) : (uint16_t)(crc << 1);
	}
	return crc;
}

namespace {
struct Crc32Table {
	uint32_t t[256];
	Crc32Table()
	{
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i << 24;
			for (int k = 0; k < 8; k++)
				c = (c & 0x80000000) ? (c << 1) ^ 0x04C11DB7 : c << 1;
			t[i] = c;
		}
	}
};
} // namespace

uint32_t crc32Mpeg(const uint8_t *p, size_t n)
{
	static const Crc32Table tab;	/* thread-safe static init */
	uint32_t crc = 0xFFFFFFFF;
	while (n--)
		crc = (crc << 8) ^ tab.t[((crc >> 24) ^ *p++) & 0xFF];
	return crc;
}

} // namespace tdmb
