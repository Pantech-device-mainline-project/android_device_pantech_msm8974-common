/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * The playback side: a thread reading the tuner (or a file), the demux and
 * the audio decoding, with the results sent to a Sink (Java or tdmbtest).
 */
#pragma once

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#include <atomic>
#include <string>

#include "cas.h"
#include "h264.h"
#include "tsdemux.h"
#include "tuner.h"
#include "vodec.h"

namespace tdmb {

enum { ERR_NO_SIGNAL = 1, ERR_STREAM = 2, ERR_AUDIO = 3 };
enum { TYPE_DAB = 1, TYPE_DMB = 2, TYPE_DATA = 3 };

class Sink {
public:
	virtual ~Sink() {}
	/* Called on the playback thread before / after everything else. */
	virtual void threadStart() {}
	virtual void threadStop() {}
	/*
	 * Annex-B (start codes included) codec config: H.264 csd0 = SPS,
	 * csd1 = PPS; HEVC csd0 = VPS + SPS + PPS, csd1 empty.
	 */
	virtual void videoFormat(bool hevc, int width, int height, const Bytes &csd0,
				 const Bytes &csd1) = 0;
	virtual void videoFrame(const uint8_t *p, size_t n, int64_t ptsUs, bool key) = 0;
	virtual void audioFormat(int sampleRate, int channels) = 0;
	virtual void audioPcm(const uint8_t *p, size_t n, int64_t ptsUs) = 0;
	virtual void error(int code, const char *msg) = 0;
};

/*
 * How raw AAC/BSAC AUs reach the VisualOn decoder:
 *   AAC_RAW   the AudioSpecificConfig through VO_PID_COMMON_HEADDATA, raw AUs
 *   AAC_ADTS  each AU behind an ADTS header, VO_PID_AAC_FRAMETYPE = 1
 *             (AAC-LC / HE-AAC only; BSAC stays raw)
 *   AAC_AUTO  raw first, ADTS after 20 AUs in a row without output
 * Default AUTO; the property debug.tdmb.aacmode (raw|adts|auto) or tdmbtest -a
 * selects another.
 */
/* AAC_ADTS_IN: the stream itself is ADTS (plain PES, stream_type 0x0F: the HD services) */
enum AacMode { AAC_AUTO, AAC_RAW, AAC_ADTS, AAC_ADTS_IN };
extern int g_aacMode;		/* -1: read the property at each start */

/* Real-time pacing for file playback, on the PCR (or AU timestamps without one). */
class Pacer {
public:
	explicit Pacer(std::atomic<bool> *stop) : stop_(stop) {}
	void pcr(int64_t us) { pcrSeen_ = true; at(us); }
	void pts(int64_t us) { if (!pcrSeen_ && us >= 0) at(us); }

private:
	void at(int64_t us);
	std::atomic<bool> *stop_;
	bool pcrSeen_ = false;
	int64_t baseMedia_ = -1, baseWall_ = 0;
};

class Pipeline : public DemuxListener, public PcmSink {
public:
	Pipeline(Sink *sink, int type, Pacer *pacer);
	void feed(const uint8_t *p, size_t n);
	void flush() { if (type_ == TYPE_DMB) demux_.flush(); }
	void logStats();

	/* DemuxListener */
	void onPcr(int64_t us) override;
	void onEsConfig(EsKind kind, const EsDesc &es) override;
	void onAccessUnit(EsKind kind, const uint8_t *p, size_t n, int64_t ptsUs, bool rap) override;
	bool onTsPacket(uint8_t *pkt) override;
	void onCatSection(const uint8_t *p, size_t n) override;
	void onPmtSection(const uint8_t *p, size_t n) override;
	/* PcmSink */
	void pcm(const int16_t *s, size_t bytes, int sampleRate, int channels) override;

private:
	void video(const uint8_t *p, size_t n, int64_t ptsUs, bool rap);
	void audioAu(const uint8_t *p, size_t n, int64_t ptsUs);
	bool openAac(int mode);
	void decodeResult(int frames);

	Sink *sink_;
	int type_;
	Pacer *pacer_;
	TsDemux demux_;
	TsCas cas_;
	MpaFramer framer_;

	/* video */
	AvcConfig avc_;
	bool hevc_ = false;
	Bytes vps_, sps_, pps_;
	bool formatDirty_ = true, gotKey_ = false;
	int64_t firstVideoWall_ = -1, lastVideoPts_ = -1, videoStep_ = 66667;
	unsigned videoFrames_ = 0, videoDropped_ = 0;

	/* audio */
	VoDecoder dec_;
	Bytes asc_;
	Asc ascInfo_;
	int aacMode_ = AAC_RAW, wantMode_ = AAC_AUTO;
	int failRun_ = 0;
	bool mp2Failed_ = false;
	int64_t lastAudioErrorUs_ = -100000000;
	int64_t pendingPts_ = -1, nextAudioPts_ = 0;
	int rate_ = 0, channels_ = 0;
	unsigned audioFrames_ = 0, audioAus_ = 0;
	Bytes tmp_;
	Bytes adts_;	/* ADTS bytes not decoded yet: a frame may span two PES */
};

class Player {
public:
	~Player() { stop(); }
	bool startTuner(Tuner *t, uint32_t freqKhz, int subchId, int type, int bitrateKbps, Sink *sink);
	bool startFile(const char *path, int type, Sink *sink, bool pace = true);
	/* Joins the thread and deletes the sink. */
	void stop();
	bool running() const { return started_ && !done_; }

private:
	bool spawn();
	static void *entry(void *arg);
	void run();
	void runTuner(Pipeline &pl);
	void runFile(Pipeline &pl);

	Tuner *tuner_ = nullptr;
	uint32_t freq_ = 0;
	int subch_ = 0, type_ = 0;
	std::string path_;
	bool file_ = false, pace_ = true;
	Sink *sink_ = nullptr;
	pthread_t thread_;
	bool started_ = false;
	std::atomic<bool> stop_{false}, done_{false};
};

} // namespace tdmb
