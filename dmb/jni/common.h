/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Small helpers shared by the T-DMB native engine: logging, time, a bit
 * reader and the CRCs used by the FIC and the MPEG-2 PSI.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include <android/log.h>

namespace tdmb {

/* Every message goes to logcat with the tag "TdmbNative"; tdmbtest mirrors it to stderr. */
extern bool g_logToStderr;
void logPrint(int prio, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#define LOGV(...) ::tdmb::logPrint(ANDROID_LOG_VERBOSE, __VA_ARGS__)
#define LOGD(...) ::tdmb::logPrint(ANDROID_LOG_DEBUG, __VA_ARGS__)
#define LOGI(...) ::tdmb::logPrint(ANDROID_LOG_INFO, __VA_ARGS__)
#define LOGW(...) ::tdmb::logPrint(ANDROID_LOG_WARN, __VA_ARGS__)
#define LOGE(...) ::tdmb::logPrint(ANDROID_LOG_ERROR, __VA_ARGS__)

static inline int64_t nowUs()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

/* Sleeps until the CLOCK_MONOTONIC time t (µs); returns at once if it is past. */
void sleepUntilUs(int64_t t);

/* CRC16-CCITT (x^16 + x^12 + x^5 + 1), preset 0xFFFF, no final inversion. */
uint16_t crc16Ccitt(const uint8_t *p, size_t n);
/* MPEG-2 CRC32 (ISO/IEC 13818-1 Annex A): poly 0x04C11DB7, preset ~0, no reflection. */
uint32_t crc32Mpeg(const uint8_t *p, size_t n);

/* MSB-first bit reader. Reading past the end yields zeros and sets err. */
struct BitReader {
	const uint8_t *p;
	size_t bits;
	size_t pos = 0;
	bool err = false;

	BitReader(const uint8_t *data, size_t bytes) : p(data), bits(bytes * 8) {}

	size_t left() const { return pos < bits ? bits - pos : 0; }
	uint32_t get(int n)	/* n <= 32 */
	{
		uint32_t v = 0;
		for (int i = 0; i < n; i++, pos++) {
			v <<= 1;
			if (pos < bits)
				v |= (p[pos >> 3] >> (7 - (pos & 7))) & 1;
			else
				err = true;
		}
		return v;
	}
	uint64_t get64(int n)	/* n <= 64 */
	{
		if (n <= 32)
			return get(n);
		uint64_t hi = get(n - 32);
		return (hi << 32) | get(32);
	}
	bool bit() { return get(1) != 0; }
	void skip(size_t n) { pos += n; if (pos > bits) err = true; }
	void align() { pos = (pos + 7) & ~(size_t)7; }
	/* Exp-Golomb (ITU-T H.264 9.1) */
	uint32_t ue()
	{
		int zeros = 0;
		while (!bit()) {
			if (err || ++zeros > 31)
				return err = true, 0;
		}
		return zeros ? ((1u << zeros) - 1 + get(zeros)) : 0;
	}
	int32_t se()
	{
		uint32_t k = ue();
		return (k & 1) ? (int32_t)((k + 1) / 2) : -(int32_t)(k / 2);
	}
};

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

} // namespace tdmb
