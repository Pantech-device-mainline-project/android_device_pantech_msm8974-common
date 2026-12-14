/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * The stock VisualOn audio decoders (libvoAACDec.so: AAC/HE-AAC/ER BSAC,
 * libvoMP3Dec.so: MPEG-1/2 layers I-III), loaded with dlopen, plus the
 * audio bitstream helpers around them.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <vector>

#include "voAudio.h"

namespace tdmb {

/*
 * AAC decoder parameter ids. voAAC.h in AOSP only has the encoder ones; these
 * come from reading voAACDecSetParam in the stock libvoAACDec.so:
 *   0x42211001 stores an audio object type (accepts 1,2,4,5,17,19,22,23,29,39)
 *   0x42211002 stores the stream format. 0 (the default after Init) is raw
 *              with autodetection of ADTS (0xFFF sync) and ADIF ("ADIF");
 *              in DecodeOneFrame 1 leads to ParseADTSHeader, 4 to ParserLatm,
 *              3 is handled in HEADDATA next to the ELD/LD path.
 *   0x42211004 / 0x42211005 plain flags (likely disable SBR / PS)
 */
#define VO_PID_AAC_Mdoule_DEC	0x42211000
#define VO_PID_AAC_PROFILE	(VO_PID_AAC_Mdoule_DEC | 0x0001)
#define VO_PID_AAC_FRAMETYPE	(VO_PID_AAC_Mdoule_DEC | 0x0002)
#define VOAAC_FT_RAW_OR_AUTO	0
#define VOAAC_FT_ADTS		1

class PcmSink {
public:
	virtual ~PcmSink() {}
	virtual void pcm(const int16_t *s, size_t bytes, int sampleRate, int channels) = 0;
};

class VoDecoder {
public:
	enum Codec { AAC, MP3 };
	~VoDecoder() { close(); }

	bool open(Codec c);
	void close();
	bool isOpen() const { return h_ != nullptr; }
	uint32_t setParam(int32_t id, void *data, const char *name);

	/*
	 * Decodes one input buffer (an AU or MP2 frame); sends every output
	 * frame to sink. Returns the number of output frames, -1 on error.
	 */
	/*
	 * maxFrames: the outputs to take from this input. A raw AAC/BSAC AU is
	 * exactly one frame, and the stock BSAC decoder never asks for more
	 * input after it: it hands the same frame out again and again.
	 */
	int decode(const uint8_t *p, size_t n, PcmSink *sink, int maxFrames = 16);

private:
	VO_AUDIO_CODECAPI api_ = {};
	VO_HANDLE h_ = nullptr;
	Codec codec_ = AAC;
	std::vector<uint8_t> in_;
	std::vector<int16_t> out_;
	unsigned calls_ = 0, errors_ = 0;
};

/* 14496-3 1.6.2.1 AudioSpecificConfig (the parts we need) */
struct Asc {
	int aot = 0, sfi = 0, sampleRate = 0, channels = 0;
	int extAot = 0, extSampleRate = 0;
};
bool parseAsc(const uint8_t *p, size_t n, Asc *a);

/* 7-byte ADTS header (13818-7 6.2.1 / 14496-3 1.A.2.2) for an AAC-LC core; false if not possible */
bool makeAdtsHeader(const Asc &a, size_t payload, uint8_t h[7]);

/* MPEG-1/2/2.5 audio frame header (11172-3 2.4.2.3, 13818-3 2.4.2.3) */
struct MpaHeader {
	int version = 0;	/* 1, 2, or 25 for 2.5 */
	int layer = 0, bitrate = 0, sampleRate = 0, channels = 0;
	int frameLen = 0, samples = 0;
};
bool parseMpaHeader(const uint8_t *p, MpaHeader *h);

/* Splits a byte stream into MPEG audio frames, finding and keeping sync. */
class MpaFramer {
public:
	template <typename F>
	void push(const uint8_t *p, size_t n, F f)
	{
		buf_.insert(buf_.end(), p, p + n);
		size_t i = 0;
		while (buf_.size() - i >= 4) {
			MpaHeader h;
			const uint8_t *b = buf_.data() + i;
			size_t avail = buf_.size() - i;
			if (!parseMpaHeader(b, &h)) {
				i++, synced_ = false;
				continue;
			}
			if ((size_t)h.frameLen > avail)
				break;
			/* not synced yet: want the next header too before trusting this one */
			if (!synced_) {
				if ((size_t)h.frameLen + 4 > avail)
					break;
				MpaHeader h2;
				if (!parseMpaHeader(b + h.frameLen, &h2) || h2.sampleRate != h.sampleRate) {
					i++;
					continue;
				}
			}
			synced_ = true;
			f(b, (size_t)h.frameLen, h);
			i += h.frameLen;
		}
		buf_.erase(buf_.begin(), buf_.begin() + i);
		if (buf_.size() > 65536)
			buf_.clear();
	}
	void reset() { buf_.clear(); synced_ = false; }

private:
	std::vector<uint8_t> buf_;
	bool synced_ = false;
};

} // namespace tdmb
