/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * H.264 helpers: Annex-B NAL walking, avcC (ISO/IEC 14496-15 5.2.4.1) and
 * the SPS picture size (ITU-T H.264 7.3.2.1.1).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace tdmb {

typedef std::vector<uint8_t> Bytes;

struct AvcConfig {
	int lengthSize = 4;
	std::vector<Bytes> sps, pps;	/* raw NALs, header byte included */
};

bool parseAvcC(const uint8_t *p, size_t n, AvcConfig *c);

/* HEVC: the parameter sets go in vps (VPS), sps and pps of an AvcConfig */
struct HevcParams {
	std::vector<Bytes> vps;
};
/* 14496-15 8.3.3.1 HEVCDecoderConfigurationRecord */
bool parseHvcC(const uint8_t *p, size_t n, AvcConfig *c, HevcParams *h);

/* NAL unit type: H.264 7.3.1 (5 bits), H.265 7.3.1.2 (6 bits after F) */
static inline int nalType(const uint8_t *nal, bool hevc)
{
	return hevc ? (nal[0] >> 1) & 0x3F : nal[0] & 0x1F;
}

/* True when the buffer starts with a 00 00 01 or 00 00 00 01 start code. */
bool isAnnexB(const uint8_t *p, size_t n);

/*
 * Length-prefixed NALs (lengthSize 1, 2 or 4) to Annex-B, appended to out.
 * False (out untouched) unless the lengths chain exactly to the end.
 */
bool lengthToAnnexB(const uint8_t *p, size_t n, int lengthSize, Bytes *out);

/* Calls f(nal, len) for each NAL of an Annex-B buffer (start codes stripped). */
template <typename F>
void forEachNal(const uint8_t *p, size_t n, F f)
{
	size_t i = 0, start = (size_t)-1;
	while (i + 3 <= n) {
		if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
			if (start != (size_t)-1) {
				size_t end = i;
				while (end > start && p[end - 1] == 0)	/* trailing_zero_8bits / 4-byte codes */
					end--;
				if (end > start)
					f(p + start, end - start);
			}
			i += 3;
			start = i;
		} else {
			i++;
		}
	}
	if (start != (size_t)-1 && start < n)
		f(p + start, n - start);
}

/* Width and height of an SPS NAL (header byte included); false if unparsable. */
bool parseSpsSize(const uint8_t *nal, size_t n, int *width, int *height);

/* Appends 00 00 00 01 + nal. */
void appendAnnexB(Bytes *out, const uint8_t *nal, size_t n);

} // namespace tdmb
