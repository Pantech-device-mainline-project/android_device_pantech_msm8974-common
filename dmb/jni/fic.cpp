/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "fic.h"

#include <string.h>

#include "common.h"
#include "tuner.h"

namespace tdmb {

/*
 * EN 300 401 Table 6: UEP sub-channel sizes, indexed by the 6-bit table index
 * of the FIG 0/1 short form. Only the bit rate (kbit/s) is used here; the
 * size (CU) and protection level are kept for reference / logging.
 */
static const struct { uint16_t size; uint8_t level; uint16_t bitrate; } kUep[64] = {
	{16, 5, 32}, {21, 4, 32}, {24, 3, 32}, {29, 2, 32}, {35, 1, 32},
	{24, 5, 48}, {29, 4, 48}, {35, 3, 48}, {42, 2, 48}, {52, 1, 48},
	{29, 5, 56}, {35, 4, 56}, {42, 3, 56}, {52, 2, 56},
	{32, 5, 64}, {42, 4, 64}, {48, 3, 64}, {58, 2, 64}, {70, 1, 64},
	{40, 5, 80}, {52, 4, 80}, {58, 3, 80}, {70, 2, 80}, {84, 1, 80},
	{48, 5, 96}, {58, 4, 96}, {70, 3, 96}, {84, 2, 96}, {104, 1, 96},
	{58, 5, 112}, {70, 4, 112}, {84, 3, 112}, {104, 2, 112},
	{64, 5, 128}, {84, 4, 128}, {96, 3, 128}, {116, 2, 128}, {140, 1, 128},
	{80, 5, 160}, {104, 4, 160}, {116, 3, 160}, {140, 2, 160}, {168, 1, 160},
	{96, 5, 192}, {116, 4, 192}, {140, 3, 192}, {168, 2, 192}, {208, 1, 192},
	{116, 5, 224}, {140, 4, 224}, {168, 3, 224}, {208, 2, 224}, {232, 1, 224},
	{128, 5, 256}, {168, 4, 256}, {192, 3, 256}, {232, 2, 256}, {280, 1, 256},
	{160, 5, 320}, {208, 4, 320}, {280, 2, 320},
	{192, 5, 384}, {280, 3, 384}, {416, 1, 384},
};

int FicService::type() const
{
	if (!hasPrimary || subchId < 0)
		return 0;
	if (tmid == 0)			/* MSC stream audio: ASCTy 0 = MPEG-1/2 Layer II */
		return ty == 0 ? 1 : 3;
	if (tmid == 1)			/* MSC stream data: DSCTy 24 = MPEG-2 TS (TS 102 427) */
		return ty == 24 ? 2 : 3;
	return 0;
}

void FicParser::reset()
{
	haveEid = haveLabel = false;
	eid = 0;
	memset(label, 0, sizeof(label));
	services.clear();
	for (auto &s : subch)
		s = FicSubchannel();
	fibsOk = fibsBad = 0;
	lastChangeUs = nowUs();
}

void FicParser::changed()
{
	lastChangeUs = nowUs();
}

FicService *FicParser::service(uint32_t sid, bool sid32)
{
	for (auto &s : services)
		if (s.sid == sid && s.sid32 == sid32)
			return &s;
	FicService s;
	s.sid = sid;
	s.sid32 = sid32;
	services.push_back(s);
	changed();
	return &services.back();
}

void FicParser::feedFib(const uint8_t *fib)
{
	/*
	 * 5.2.1: the CRC covers the 30 FIB data bytes; CCITT polynomial,
	 * preset to all ones, and the transmitted CRC word is inverted.
	 */
	uint16_t crc = (uint16_t)~crc16Ccitt(fib, 30);
	if (crc != rd16(fib + 30)) {
		fibsBad++;
		return;
	}
	fibsOk++;

	int off = 0;
	while (off < 30) {
		uint8_t h = fib[off];
		if (h == 0xFF)		/* end marker, then padding (5.2.1) */
			break;
		int type = h >> 5, len = h & 0x1F;
		off++;
		if (len == 0 || off + len > 30)
			break;
		if (type == 0)
			fig0(fib + off, len);
		else if (type == 1)
			fig1(fib + off, len);
		off += len;
	}
}

/* FIG type 0 (5.2.2.1): C/N(1) OE(1) P/D(1) Extension(5), then the data field. */
void FicParser::fig0(const uint8_t *p, int len)
{
	int cn = p[0] >> 7, oe = (p[0] >> 6) & 1, pd = (p[0] >> 5) & 1, ext = p[0] & 0x1F;
	const uint8_t *d = p + 1, *end = p + len;

	if (oe)		/* other ensemble */
		return;

	switch (ext) {
	case 0:		/* 6.4: EId(16), change flags(2), Al(1), CIF count(13) */
		if (end - d >= 2) {
			uint16_t e = rd16(d);
			if (!haveEid || e != eid) {
				eid = e;
				haveEid = true;
				changed();
			}
		}
		break;

	case 1:		/* 6.2.1: sub-channel organization */
		if (cn)	/* next configuration */
			break;
		while (end - d >= 3) {
			int id = d[0] >> 2;
			int start = (d[0] & 3) << 8 | d[1];
			bool longForm = d[2] & 0x80;
			FicSubchannel s;
			s.valid = true;
			s.startAddr = start;
			if (!longForm) {
				/* short form: table switch(1), table index(6) -> Table 6 */
				int idx = d[2] & 0x3F;
				s.sizeCu = kUep[idx].size;
				s.bitrate = kUep[idx].bitrate;
				d += 3;
			} else {
				if (end - d < 4)
					break;
				/* long form: option(3), protection level(2), size(10) -- EEP, 6.2.1 / Tables 7, 8 */
				int option = (d[2] >> 4) & 7, level = (d[2] >> 2) & 3;
				int size = (d[2] & 3) << 8 | d[3];
				s.sizeCu = size;
				if (option == 0) {		/* EEP-A: size = n * {12,8,6,4}, rate = 8n */
					static const int a[4] = {12, 8, 6, 4};
					s.bitrate = size / a[level] * 8;
				} else if (option == 1) {	/* EEP-B: size = n * {27,21,18,15}, rate = 32n */
					static const int b[4] = {27, 21, 18, 15};
					s.bitrate = size / b[level] * 32;
				}
				d += 4;
			}
			FicSubchannel &o = subch[id];
			if (!o.valid || o.bitrate != s.bitrate || o.startAddr != s.startAddr || o.sizeCu != s.sizeCu) {
				o = s;
				changed();
			}
		}
		break;

	case 2:		/* 6.3.1: basic service and service component definition */
		if (cn)
			break;
		for (;;) {
			int sidLen = pd ? 4 : 2;
			if (end - d < sidLen + 1)
				break;
			uint32_t sid = pd ? rd32(d) : rd16(d);
			d += sidLen;
			int ncomp = d[0] & 0x0F;	/* Rfa(1) CAId(3) NumberOfServiceComponents(4) */
			d++;
			if (end - d < 2 * ncomp)
				break;
			FicService *s = service(sid, pd);
			for (int i = 0; i < ncomp; i++, d += 2) {
				/*
				 * TMId(2), then for TMId 0/1: ASCTy or DSCTy(6), SubChId(6);
				 * TMId 3: SCId(12). Then P/S(1), CA flag(1).
				 */
				int tmid = d[0] >> 6;
				bool primary = d[1] & 2;
				if (!primary)
					continue;
				int ty = -1, sc = -1;
				if (tmid == 0 || tmid == 1) {
					ty = d[0] & 0x3F;
					sc = d[1] >> 2;
				}
				if (!s->hasPrimary || s->tmid != tmid || s->ty != ty || s->subchId != sc) {
					s->hasPrimary = true;
					s->tmid = tmid;
					s->ty = ty;
					s->subchId = sc;
					changed();
				}
			}
		}
		break;
	}
}

/*
 * FIG type 1 (5.2.2.2 / 8.1.13): Charset(4) OE(1) Extension(3), identifier,
 * 16 label bytes, character flag field(16). Korean broadcasters put EUC-KR
 * (KS X 1001) bytes here whatever the charset says, so keep the raw bytes.
 */
void FicParser::fig1(const uint8_t *p, int len)
{
	int oe = (p[0] >> 3) & 1, ext = p[0] & 7;
	if (oe)
		return;
	int idLen = ext == 5 ? 4 : 2;	/* 1/5: data service label, 32-bit SId */
	if (len < 1 + idLen + 16)
		return;
	const uint8_t *id = p + 1, *lab = p + 1 + idLen;

	uint8_t *dst = nullptr;
	bool *has = nullptr;
	if (ext == 0) {			/* ensemble label */
		if (haveEid && rd16(id) != eid)
			return;
		dst = label;
		has = &haveLabel;
	} else if (ext == 1 || ext == 5) {	/* programme / data service label */
		FicService *s = service(ext == 5 ? rd32(id) : rd16(id), ext == 5);
		dst = s->label;
		has = &s->hasLabel;
	} else {
		return;
	}
	if (!*has || memcmp(dst, lab, 16)) {
		memcpy(dst, lab, 16);
		*has = true;
		changed();
	}
}

bool FicParser::complete(int64_t now, int64_t stableUs) const
{
	if (!haveEid || services.empty() || now - lastChangeUs < stableUs)
		return false;
	for (auto &s : services) {
		if (!s.hasLabel || !s.hasPrimary)
			return false;
		if (s.subchId >= 0 && !subch[s.subchId].valid)
			return false;
	}
	return true;
}

bool scanEnsemble(Tuner &t, uint32_t freqKhz, int timeoutMs, FicParser *fic)
{
	int64_t t0 = nowUs();
	bool locked;
	fic->reset();
	if (!t.tune(freqKhz, &locked) || !locked) {
		LOGI("scan %u kHz: no lock (%lld ms)", freqKhz, (long long)(nowUs() - t0) / 1000);
		return false;
	}
	std::vector<uint8_t> buf(64 * 1024);
	int64_t deadline = t0 + (int64_t)timeoutMs * 1000;
	for (int64_t now = nowUs(); now < deadline; now = nowUs()) {
		int n = t.read(buf.data(), buf.size(), 100);
		if (n < 0)
			break;
		forEachRecord(buf.data(), n, [fic](int type, int, const uint8_t *d, size_t len) {
			if (type != FC8080_RECORD_FIC)
				return;
			for (size_t o = 0; o + 32 <= len; o += 32)
				fic->feedFib(d + o);
		});
		if (fic->complete(nowUs()))
			break;
	}
	LOGI("scan %u kHz: EId 0x%04x, %zu services, FIBs %d ok %d bad, %s, %lld ms", freqKhz,
	     fic->eid, fic->services.size(), fic->fibsOk, fic->fibsBad,
	     fic->complete(nowUs()) ? "complete" : "timeout", (long long)(nowUs() - t0) / 1000);
	return true;
}

} // namespace tdmb
