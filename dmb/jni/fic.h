/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * FIC parser, ETSI EN 300 401 clause 5.2 (FIB/FIG), 6 (MCI) and 8.1 (labels).
 */
#pragma once

#include <stdint.h>

#include <vector>

namespace tdmb {

struct FicService {
	uint32_t sid = 0;
	bool sid32 = false;		/* P/D = 1: 32-bit (data) SId */
	bool hasLabel = false;
	uint8_t label[16] = {};
	bool hasPrimary = false;	/* primary component seen in FIG 0/2 */
	int tmid = -1;			/* transport mechanism of the primary component */
	int ty = -1;			/* ASCTy (TMId 0) or DSCTy (TMId 1) */
	int subchId = -1;

	/* 1 radio (DAB MP2), 2 TV (DMB), 3 data, 0 not playable as a stream */
	int type() const;
};

struct FicSubchannel {
	bool valid = false;
	int startAddr = 0;
	int sizeCu = 0;
	int bitrate = 0;		/* kbit/s */
};

class FicParser {
public:
	FicParser() { reset(); }
	void reset();

	/* One 32-byte FIB: 30 bytes of FIGs, then the CRC. Bad FIBs are dropped. */
	void feedFib(const uint8_t *fib);

	/*
	 * True once the ensemble id, at least one service, and the labels and
	 * subchannels of all services have been there unchanged for stableUs.
	 */
	bool complete(int64_t now, int64_t stableUs = 1000000) const;
	bool hasServices() const { return !services.empty(); }

	bool haveEid = false;
	uint16_t eid = 0;
	bool haveLabel = false;
	uint8_t label[16] = {};
	std::vector<FicService> services;
	FicSubchannel subch[64];
	int fibsOk = 0, fibsBad = 0;
	int64_t lastChangeUs = 0;

private:
	void fig0(const uint8_t *p, int len);
	void fig1(const uint8_t *p, int len);
	FicService *service(uint32_t sid, bool sid32);
	void changed();
};

class Tuner;
/*
 * Tunes freqKhz and feeds the FIC to fic until it is complete or timeoutMs
 * has passed (counted from the tune). False when there is no lock.
 */
bool scanEnsemble(Tuner &t, uint32_t freqKhz, int timeoutMs, FicParser *fic);

} // namespace tdmb
