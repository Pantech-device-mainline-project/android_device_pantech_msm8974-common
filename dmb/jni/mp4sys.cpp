/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "mp4sys.h"

#include "common.h"

namespace tdmb {

/* Class tags, 14496-1 Table 1 */
enum {
	TAG_OD = 0x01, TAG_IOD = 0x02, TAG_ES = 0x03, TAG_DECCONFIG = 0x04,
	TAG_DSI = 0x05, TAG_SLCONFIG = 0x06, TAG_ES_ID_INC = 0x0E, TAG_ES_ID_REF = 0x0F,
	TAG_MP4_IOD = 0x10, TAG_MP4_OD = 0x11,
};
/* OD command tags, 14496-1 Table 3 */
enum { CMD_OD_UPDATE = 0x01, CMD_OD_REMOVE = 0x02, CMD_ES_UPDATE = 0x03 };

/*
 * 14496-1 8.3.3 expandable class header: tag(8), then sizeOfInstance in 1-4
 * bytes of 7 bits, MSB = "next byte". Returns the header length, 0 on error.
 */
static size_t descHeader(const uint8_t *p, size_t n, int *tag, size_t *len)
{
	if (n < 2)
		return 0;
	*tag = p[0];
	size_t size = 0, i = 1;
	for (;;) {
		if (i >= n || i > 4)
			return 0;
		uint8_t b = p[i++];
		size = size << 7 | (b & 0x7F);
		if (!(b & 0x80))
			break;
	}
	if (size > n - i)
		return 0;
	*len = size;
	return i;
}

/* 7.3.2.3: SLConfigDescriptor body */
static bool parseSLConfig(const uint8_t *p, size_t n, SLConfig *c)
{
	BitReader br(p, n);
	*c = SLConfig();
	c->predefined = br.get(8);
	switch (c->predefined) {
	case 0:
		c->useAUStart = br.bit();
		c->useAUEnd = br.bit();
		c->useRAP = br.bit();
		c->rapOnly = br.bit();
		c->usePadding = br.bit();
		c->useTimeStamps = br.bit();
		c->useIdle = br.bit();
		c->durationFlag = br.bit();
		c->tsRes = br.get(32);
		c->ocrRes = br.get(32);
		c->tsLen = br.get(8);
		c->ocrLen = br.get(8);
		c->auLen = br.get(8);
		c->instBitrateLen = br.get(8);
		c->degPrioLen = br.get(4);
		c->auSeqNumLen = br.get(5);
		c->pktSeqNumLen = br.get(5);
		br.get(2);	/* reserved */
		break;
	case 1:
		/* Table 14 "null SL packet header": no flags, 1000 Hz, 32-bit timestamps */
		c->tsRes = 1000;
		c->tsLen = 32;
		break;
	case 2:
		/*
		 * Table 14 "reserved for MP4 files": useTimeStampsFlag=1 with
		 * timeStampLength=0. MP4 tracks carry no SL header at all, so take
		 * it as an empty header with no timestamps.
		 */
		break;
	default:
		LOGW("SLConfig: unknown predefined %d", c->predefined);
		return false;
	}
	if (c->tsLen > 64 || c->ocrLen > 64 || c->auLen > 32 || c->auSeqNumLen > 16) {
		LOGW("SLConfig: bad lengths ts=%d ocr=%d au=%d", c->tsLen, c->ocrLen, c->auLen);
		return false;
	}
	if (c->durationFlag)
		br.skip(32 + 16 + 16);	/* timeScale, accessUnitDuration, compositionUnitDuration */
	if (!c->useTimeStamps && c->predefined == 0) {
		c->startDTS = br.get64(c->tsLen);
		c->startCTS = br.get64(c->tsLen);
	}
	c->valid = !br.err || c->predefined != 0;
	return c->valid;
}

/* 7.2.6.6: DecoderConfigDescriptor body */
static void parseDecConfig(const uint8_t *p, size_t n, EsDesc *es)
{
	if (n < 13)
		return;
	es->oti = p[0];
	es->streamType = p[1] >> 2;	/* streamType(6) upStream(1) reserved(1) */
	es->hasDecConfig = true;
	/* bufferSizeDB(24) maxBitrate(32) avgBitrate(32), then sub-descriptors */
	size_t off = 13;
	while (off < n) {
		int tag;
		size_t len, h = descHeader(p + off, n - off, &tag, &len);
		if (!h)
			break;
		if (tag == TAG_DSI)
			es->dsi.assign(p + off + h, p + off + h + len);
		off += h + len;
	}
}

/* 7.2.6.5: ES_Descriptor body */
static bool parseEsDesc(const uint8_t *p, size_t n, EsDesc *es)
{
	*es = EsDesc();
	if (n < 3)
		return false;
	es->esId = rd16(p);
	uint8_t f = p[2];	/* streamDependenceFlag URL_Flag OCRstreamFlag streamPriority(5) */
	size_t off = 3;
	if (f & 0x80)
		off += 2;		/* dependsOn_ES_ID */
	if (f & 0x40) {
		if (off >= n)
			return false;
		off += 1 + p[off];	/* URLlength, URLstring */
	}
	if (f & 0x20)
		off += 2;		/* OCR_ES_Id */
	while (off < n) {
		int tag;
		size_t len, h = descHeader(p + off, n - off, &tag, &len);
		if (!h)
			break;
		if (tag == TAG_DECCONFIG)
			parseDecConfig(p + off + h, len, es);
		else if (tag == TAG_SLCONFIG)
			parseSLConfig(p + off + h, len, &es->sl);
		off += h + len;
	}
	return true;
}

/* The ES_Descriptors among the sub-descriptors at p */
static void collectEsDescs(const uint8_t *p, size_t n, std::vector<EsDesc> *out)
{
	size_t off = 0;
	while (off < n) {
		int tag;
		size_t len, h = descHeader(p + off, n - off, &tag, &len);
		if (!h)
			break;
		if (tag == TAG_ES) {
			EsDesc es;
			if (parseEsDesc(p + off + h, len, &es))
				out->push_back(es);
		}
		off += h + len;
	}
}

/*
 * (Initial)ObjectDescriptor body (7.2.6.3 / 7.2.6.4):
 * ObjectDescriptorID(10) URL_Flag(1) [includeInlineProfileLevelFlag(1)] reserved,
 * then for an IOD without URL five profile bytes, then the descriptors.
 */
static void parseObjectDesc(const uint8_t *p, size_t n, bool iod, std::vector<EsDesc> *out)
{
	if (n < 2)
		return;
	bool url = p[1] & 0x20;
	size_t off = 2;
	if (url)
		return;		/* the ODs are elsewhere: nothing we can play */
	if (iod)
		off += 5;	/* OD, scene, audio, visual, graphics profileLevelIndication */
	if (off <= n)
		collectEsDescs(p + off, n - off, out);
}

bool parseIod(const uint8_t *p, size_t n, std::vector<EsDesc> *out)
{
	int tag;
	size_t len, h = descHeader(p, n, &tag, &len);
	if (!h || (tag != TAG_IOD && tag != TAG_MP4_IOD)) {
		LOGW("IOD: bad descriptor tag 0x%02x", h ? tag : -1);
		return false;
	}
	parseObjectDesc(p + h, len, true, out);
	return true;
}

bool parseOdCommands(const uint8_t *p, size_t n, std::vector<EsDesc> *out)
{
	size_t off = 0;
	while (off < n) {
		int tag;
		size_t len, h = descHeader(p + off, n - off, &tag, &len);
		if (!h)
			return off > 0;
		const uint8_t *body = p + off + h;
		if (tag == CMD_OD_UPDATE) {
			/* 7.2.5.3: ObjectDescriptorUpdate { ObjectDescriptor OD[1..255] } */
			size_t o = 0;
			while (o < len) {
				int t;
				size_t l, hh = descHeader(body + o, len - o, &t, &l);
				if (!hh)
					break;
				if (t == TAG_OD || t == TAG_MP4_OD)
					parseObjectDesc(body + o + hh, l, false, out);
				o += hh + l;
			}
		} else if (tag == CMD_ES_UPDATE) {
			/* 7.2.5.5: ES_DescriptorUpdate { ObjectDescriptorID(10) ES_Descriptor[] } */
			if (len >= 2)
				collectEsDescs(body + 2, len - 2, out);
		}
		off += h + len;
	}
	return true;
}

bool parseSLHeader(const SLConfig &sl, const uint8_t *p, size_t n, bool prevAuEnd, SLHeader *h)
{
	*h = SLHeader();
	BitReader br(p, n);

	/*
	 * 7.3.2.4.2 accessUnitStartFlag/EndFlag: when not signalled,
	 * start = previous end; end = next start (known only later). With
	 * neither flag each SL packet is one complete access unit.
	 */
	if (sl.useAUStart)
		h->auStart = br.bit();
	else
		h->auStart = sl.useAUEnd ? prevAuEnd : true;
	if (sl.useAUEnd)
		h->auEnd = br.bit();
	else
		h->auEnd = !sl.useAUStart;	/* unknown with only start flags: the demux closes on next start */

	bool ocrFlag = sl.ocrLen > 0 ? br.bit() : false;
	if (sl.useIdle)
		h->idle = br.bit();
	bool paddingFlag = sl.usePadding ? br.bit() : false;
	int paddingBits = paddingFlag ? (int)br.get(3) : 0;

	if (!h->idle && (!paddingFlag || paddingBits != 0)) {
		if (sl.pktSeqNumLen)
			br.skip(sl.pktSeqNumLen);		/* packetSequenceNumber */
		if (sl.degPrioLen && br.bit())
			br.skip(sl.degPrioLen);			/* degradationPriority */
		if (ocrFlag)
			br.skip(sl.ocrLen);			/* objectClockReference */
		if (h->auStart) {
			if (sl.useRAP)
				h->rap = br.bit();
			if (sl.auSeqNumLen)
				br.skip(sl.auSeqNumLen);
			bool dtsFlag = false, ctsFlag = false, ibFlag = false;
			if (sl.useTimeStamps) {
				dtsFlag = br.bit();
				ctsFlag = br.bit();
			}
			if (sl.instBitrateLen)
				ibFlag = br.bit();
			if (dtsFlag) {
				h->dts = br.get64(sl.tsLen);
				h->hasDts = true;
			}
			if (ctsFlag) {
				h->cts = br.get64(sl.tsLen);
				h->hasCts = true;
			}
			if (sl.auLen) {
				h->auLength = br.get(sl.auLen);
				h->hasAuLength = true;
			}
			if (ibFlag)
				br.skip(sl.instBitrateLen);
		}
	} else if (paddingFlag && paddingBits == 0) {
		h->paddingOnly = true;	/* 7.3.2.4.2: payload is all padding */
	}
	if (sl.rapOnly)
		h->rap = true;
	br.align();
	h->size = br.pos / 8;
	return !br.err;
}

} // namespace tdmb
