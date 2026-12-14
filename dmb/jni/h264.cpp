/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "h264.h"

#include "common.h"

namespace tdmb {

bool parseAvcC(const uint8_t *p, size_t n, AvcConfig *c)
{
	/*
	 * 14496-15 5.2.4.1.1 AVCDecoderConfigurationRecord: version(8)=1,
	 * profile, compat, level, 111111b lengthSizeMinusOne(2), 111b numSPS(5),
	 * {len(16) SPS}..., numPPS(8), {len(16) PPS}...
	 */
	*c = AvcConfig();
	if (n < 7 || p[0] != 1)
		return false;
	c->lengthSize = (p[4] & 3) + 1;
	size_t off = 5;
	for (int pass = 0; pass < 2; pass++) {
		if (off >= n)
			return false;
		int count = pass == 0 ? (p[off] & 0x1F) : p[off];
		off++;
		for (int i = 0; i < count; i++) {
			if (off + 2 > n)
				return false;
			size_t len = rd16(p + off);
			off += 2;
			if (off + len > n)
				return false;
			(pass == 0 ? c->sps : c->pps).push_back(Bytes(p + off, p + off + len));
			off += len;
		}
	}
	return !c->sps.empty() && !c->pps.empty();
}

bool parseHvcC(const uint8_t *p, size_t n, AvcConfig *c, HevcParams *h)
{
	/*
	 * version(8)=1, 20 more bytes of profile/level/format fields,
	 * lengthSizeMinusOne in the low 2 bits of byte 21, numOfArrays(8),
	 * then per array: type(8, low 6 bits), numNalus(16), {len(16) NAL}...
	 */
	*c = AvcConfig();
	*h = HevcParams();
	if (n < 23 || p[0] != 1)
		return false;
	c->lengthSize = (p[21] & 3) + 1;
	int arrays = p[22];
	size_t off = 23;
	for (int a = 0; a < arrays; a++) {
		if (off + 3 > n)
			return false;
		int type = p[off] & 0x3F;
		int count = rd16(p + off + 1);
		off += 3;
		for (int i = 0; i < count; i++) {
			if (off + 2 > n)
				return false;
			size_t len = rd16(p + off);
			off += 2;
			if (off + len > n)
				return false;
			Bytes nal(p + off, p + off + len);
			if (type == 32)
				h->vps.push_back(nal);
			else if (type == 33)
				c->sps.push_back(nal);
			else if (type == 34)
				c->pps.push_back(nal);
			off += len;
		}
	}
	return !h->vps.empty() && !c->sps.empty() && !c->pps.empty();
}

bool isAnnexB(const uint8_t *p, size_t n)
{
	if (n >= 3 && p[0] == 0 && p[1] == 0 && p[2] == 1)
		return true;
	return n >= 4 && p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 1;
}

void appendAnnexB(Bytes *out, const uint8_t *nal, size_t n)
{
	static const uint8_t sc[4] = {0, 0, 0, 1};
	out->insert(out->end(), sc, sc + 4);
	out->insert(out->end(), nal, nal + n);
}

bool lengthToAnnexB(const uint8_t *p, size_t n, int lengthSize, Bytes *out)
{
	/* strict: every NAL non-empty with forbidden_zero_bit 0, and the chain ends exactly at n */
	size_t off = 0;
	Bytes r;
	while (off + lengthSize <= n) {
		size_t len = 0;
		for (int i = 0; i < lengthSize; i++)
			len = len << 8 | p[off + i];
		off += lengthSize;
		if (len == 0 || len > n - off || (p[off] & 0x80))
			return false;
		appendAnnexB(&r, p + off, len);
		off += len;
	}
	if (off != n || r.empty())
		return false;
	out->insert(out->end(), r.begin(), r.end());
	return true;
}

/* Removes the emulation_prevention_three_bytes (7.4.1). */
static Bytes unescape(const uint8_t *p, size_t n)
{
	Bytes r;
	r.reserve(n);
	int zeros = 0;
	for (size_t i = 0; i < n; i++) {
		if (zeros >= 2 && p[i] == 3) {
			zeros = 0;
			continue;
		}
		zeros = p[i] == 0 ? zeros + 1 : 0;
		r.push_back(p[i]);
	}
	return r;
}

static void skipScalingList(BitReader &br, int size)
{
	int last = 8, next = 8;
	for (int j = 0; j < size; j++) {
		if (next != 0)
			next = (last + br.se() + 256) % 256;
		last = next == 0 ? last : next;
	}
}

bool parseSpsSize(const uint8_t *nal, size_t n, int *width, int *height)
{
	if (n < 4 || (nal[0] & 0x1F) != 7)
		return false;
	Bytes rbsp = unescape(nal + 1, n - 1);
	BitReader br(rbsp.data(), rbsp.size());

	int profile = br.get(8);
	br.skip(16);	/* constraint flags, level_idc */
	br.ue();	/* seq_parameter_set_id */
	int chromaFormat = 1;
	bool separateColour = false;
	if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 ||
	    profile == 83 || profile == 86 || profile == 118 || profile == 128 || profile == 138 ||
	    profile == 139 || profile == 134 || profile == 135) {
		chromaFormat = br.ue();
		if (chromaFormat == 3)
			separateColour = br.bit();
		br.ue();	/* bit_depth_luma_minus8 */
		br.ue();	/* bit_depth_chroma_minus8 */
		br.bit();	/* qpprime_y_zero_transform_bypass_flag */
		if (br.bit()) {	/* seq_scaling_matrix_present_flag */
			for (int i = 0; i < (chromaFormat != 3 ? 8 : 12); i++)
				if (br.bit())
					skipScalingList(br, i < 6 ? 16 : 64);
		}
	}
	br.ue();	/* log2_max_frame_num_minus4 */
	int pocType = br.ue();
	if (pocType == 0) {
		br.ue();	/* log2_max_pic_order_cnt_lsb_minus4 */
	} else if (pocType == 1) {
		br.bit();	/* delta_pic_order_always_zero_flag */
		br.se();
		br.se();
		uint32_t cycle = br.ue();
		if (cycle > 255)
			return false;
		for (uint32_t i = 0; i < cycle; i++)
			br.se();
	}
	br.ue();	/* max_num_ref_frames */
	br.bit();	/* gaps_in_frame_num_value_allowed_flag */
	uint32_t wMbs = br.ue() + 1, hMap = br.ue() + 1;
	bool frameMbsOnly = br.bit();
	if (!frameMbsOnly)
		br.bit();	/* mb_adaptive_frame_field_flag */
	br.bit();		/* direct_8x8_inference_flag */
	int cl = 0, cr = 0, ct = 0, cb = 0;
	if (br.bit()) {		/* frame_cropping_flag */
		cl = br.ue();
		cr = br.ue();
		ct = br.ue();
		cb = br.ue();
	}
	if (br.err || wMbs > 512 || hMap > 512)
		return false;

	/* 7.4.2.1.1: CropUnitX/Y from ChromaArrayType */
	int arrayType = separateColour ? 0 : chromaFormat;
	int subW = (arrayType == 1 || arrayType == 2) ? 2 : 1;
	int subH = arrayType == 1 ? 2 : 1;
	int cropX = arrayType ? subW : 1;
	int cropY = (arrayType ? subH : 1) * (2 - frameMbsOnly);
	int w = (int)wMbs * 16 - cropX * (cl + cr);
	int h = (int)hMap * 16 * (2 - frameMbsOnly) - cropY * (ct + cb);
	if (w <= 0 || h <= 0)
		return false;
	*width = w;
	*height = h;
	return true;
}

} // namespace tdmb
