/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * The bits of MPEG-4 Systems (ISO/IEC 14496-1) T-DMB uses: the object and
 * ES descriptors, the SLConfigDescriptor and the SL packet header.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace tdmb {

/* 14496-1 7.3.2.3 SLConfigDescriptor (custom form, or expanded from a predefined one) */
struct SLConfig {
	bool valid = false;
	int predefined = 0;
	bool useAUStart = false, useAUEnd = false, useRAP = false, rapOnly = false;
	bool usePadding = false, useTimeStamps = false, useIdle = false, durationFlag = false;
	uint32_t tsRes = 0, ocrRes = 0;
	int tsLen = 0, ocrLen = 0, auLen = 0, instBitrateLen = 0;
	int degPrioLen = 0, auSeqNumLen = 0, pktSeqNumLen = 0;
	uint64_t startDTS = 0, startCTS = 0;	/* when !useTimeStamps */
};

/* objectTypeIndication / streamType values (14496-1 Tables 5 and 6) */
enum {
	ST_OD = 0x01, ST_CLOCK = 0x02, ST_SCENE = 0x03, ST_VISUAL = 0x04, ST_AUDIO = 0x05,
	OTI_AVC = 0x21, OTI_HEVC = 0x23, OTI_MP4A = 0x40,
};

struct EsDesc {
	uint16_t esId = 0;
	int oti = 0, streamType = 0;
	std::vector<uint8_t> dsi;		/* DecoderSpecificInfo */
	SLConfig sl;
	bool hasDecConfig = false;
	bool adts = false;			/* plain ADTS PES (stream_type 0x0F) */
};

/* InitialObjectDescriptor (7.2.6.4) at p (tag included); appends its ES_Descriptors. */
bool parseIod(const uint8_t *p, size_t n, std::vector<EsDesc> *out);
/* An OD access unit: a sequence of OD commands (7.2.5); appends every ES_Descriptor found. */
bool parseOdCommands(const uint8_t *p, size_t n, std::vector<EsDesc> *out);

/* 14496-1 7.3.2.4 SL_PacketHeader, already parsed */
struct SLHeader {
	bool auStart = true, auEnd = true;
	bool rap = false, idle = false;
	bool paddingOnly = false;
	bool hasDts = false, hasCts = false;
	uint64_t dts = 0, cts = 0;
	bool hasAuLength = false;
	uint32_t auLength = 0;
	size_t size = 0;		/* header bytes */
};

/*
 * Parses the SL packet header at p. prevAuEnd is the accessUnitEndFlag of the
 * previous SL packet of the stream, for the inferred accessUnitStartFlag.
 */
bool parseSLHeader(const SLConfig &sl, const uint8_t *p, size_t n, bool prevAuEnd, SLHeader *h);

} // namespace tdmb
