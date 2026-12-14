/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * The FC8080 tuner behind /dev/tdmb (see fc8080.h).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "fc8080.h"

namespace tdmb {

class Tuner {
public:
	~Tuner() { close(); }

	bool open();		/* open + power on */
	void close();		/* power off + close */
	bool isOpen() const { return fd_ >= 0; }

	bool tune(uint32_t freqKhz, bool *locked);
	bool start(uint32_t freqKhz, int subchId, int type, int bitrateKbps);
	void stop();
	bool signal(struct fc8080_signal *s);

	/*
	 * Waits up to timeoutMs for data and reads whole records into buf
	 * (cap >= FC8080_RECORD_MAX). Returns the byte count, 0 on timeout,
	 * -1 on error.
	 */
	int read(uint8_t *buf, size_t cap, int timeoutMs);

private:
	int fd_ = -1;
};

/*
 * Walks the records of one read(): calls f(type, subchId, data, len) for
 * each well-formed record and stops at the first truncated one.
 */
template <typename F>
void forEachRecord(const uint8_t *buf, int n, F f)
{
	int off = 0;
	while (off + (int)sizeof(struct fc8080_record) <= n) {
		struct fc8080_record r;
		__builtin_memcpy(&r, buf + off, sizeof(r));
		off += sizeof(r);
		if (off + r.length > n)
			break;
		f(r.type, r.subch_id, buf + off, (size_t)r.length);
		off += r.length;
	}
}

} // namespace tdmb
