/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "player.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include "common.h"

namespace tdmb {

int g_aacMode = -1;

static int aacModeNow()
{
	if (g_aacMode >= 0)
		return g_aacMode;
	char v[PROP_VALUE_MAX] = "";
	__system_property_get("debug.tdmb.aacmode", v);
	if (!strcmp(v, "raw"))
		return AAC_RAW;
	if (!strcmp(v, "adts"))
		return AAC_ADTS;
	return AAC_AUTO;
}

/* ---- Pacer ---- */

void Pacer::at(int64_t us)
{
	int64_t now = nowUs();
	/* (re)anchor at the start and on a jump: > 2 s back or > 10 s ahead of the wall clock */
	if (baseMedia_ < 0 || us - baseMedia_ < -2000000 ||
	    us - baseMedia_ > now - baseWall_ + 10000000) {
		baseMedia_ = us;
		baseWall_ = now;
		return;
	}
	int64_t target = baseWall_ + (us - baseMedia_);
	while (target > now && !stop_->load()) {
		sleepUntilUs(target - now > 100000 ? now + 100000 : target);
		now = nowUs();
	}
}

/* ---- Pipeline ---- */

Pipeline::Pipeline(Sink *sink, int type, Pacer *pacer)
	: sink_(sink), type_(type), pacer_(pacer), demux_(this)
{
	demux_.reset();
	wantMode_ = aacModeNow();
	LOGI("pipeline: type %d, AAC mode %s", type,
	     wantMode_ == AAC_RAW ? "raw" : wantMode_ == AAC_ADTS ? "adts" : "auto");
}

void Pipeline::feed(const uint8_t *p, size_t n)
{
	if (type_ == TYPE_DMB) {
		demux_.push(p, n);
		return;
	}
	if (type_ != TYPE_DAB)
		return;
	/* DAB: MPEG-1/2 Layer II frames (EN 300 401 7.1); records need not be frame aligned */
	framer_.push(p, n, [this](const uint8_t *f, size_t len, const MpaHeader &h) {
		if (!dec_.isOpen()) {
			if (mp2Failed_)
				return;
			LOGI("MPEG audio: v%d layer %d %d kbit/s %d Hz %d ch, frame %d bytes",
			     h.version, h.layer, h.bitrate, h.sampleRate, h.channels, h.frameLen);
			if (!dec_.open(VoDecoder::MP3)) {
				mp2Failed_ = true;
				sink_->error(ERR_AUDIO, "cannot open the MP2 decoder");
				return;
			}
		}
		audioAus_++;
		decodeResult(dec_.decode(f, len, this, 1));
	});
}

void Pipeline::logStats()
{
	LOGI("stats: TS packets %d errors %d cc %d damaged AUs %d | video %u frames %u dropped | "
	     "audio %u AUs %u frames", demux_.packets, demux_.errors, demux_.ccErrors,
	     demux_.damagedAus, videoFrames_, videoDropped_, audioAus_, audioFrames_);
}

void Pipeline::onPcr(int64_t us)
{
	if (pacer_)
		pacer_->pcr(us);
}

/* The HD services are scrambled: see cas.h */
bool Pipeline::onTsPacket(uint8_t *pkt)
{
	return cas_.packet(pkt);
}

void Pipeline::onCatSection(const uint8_t *p, size_t n)
{
	cas_.onCat(p, n);
}

void Pipeline::onPmtSection(const uint8_t *p, size_t n)
{
	cas_.onPmt(p, n);
}

void Pipeline::onEsConfig(EsKind kind, const EsDesc &es)
{
	if (kind == ES_VIDEO) {
		const Bytes &d = es.dsi;
		bool hevc = es.oti == OTI_HEVC;
		if (hevc != hevc_) {
			hevc_ = hevc;
			vps_.clear();
			sps_.clear();
			pps_.clear();
			gotKey_ = false;
			formatDirty_ = true;
		}
		LOGI("video codec %s", hevc_ ? "HEVC" : "H.264");
		AvcConfig c;
		HevcParams hp;
		if (!d.empty() && !hevc_ && parseAvcC(d.data(), d.size(), &c)) {
			avc_ = c;
		} else if (!d.empty() && hevc_ && parseHvcC(d.data(), d.size(), &c, &hp)) {
			avc_ = c;
			if (hp.vps[0] != vps_) {
				vps_ = hp.vps[0];
				formatDirty_ = true;
			}
		} else if (!d.empty() && isAnnexB(d.data(), d.size())) {
			/* some muxers put Annex-B parameter sets in the DSI */
			avc_ = AvcConfig();
			forEachNal(d.data(), d.size(), [this](const uint8_t *nal, size_t len) {
				int t = nalType(nal, hevc_);
				if (t == (hevc_ ? 32 : -1))
					vps_.assign(nal, nal + len);
				else if (t == (hevc_ ? 33 : 7))
					avc_.sps.push_back(Bytes(nal, nal + len));
				else if (t == (hevc_ ? 34 : 8))
					avc_.pps.push_back(Bytes(nal, nal + len));
			});
		} else {
			if (!d.empty())
				LOGW("video DSI (%zu bytes) is neither avcC nor Annex-B", d.size());
			return;
		}
		LOGI("video config: avcC length size %d, %zu SPS, %zu PPS", avc_.lengthSize,
		     avc_.sps.size(), avc_.pps.size());
		if (!avc_.sps.empty() && avc_.sps[0] != sps_) {
			sps_ = avc_.sps[0];
			formatDirty_ = true;
		}
		if (!avc_.pps.empty() && avc_.pps[0] != pps_) {
			pps_ = avc_.pps[0];
			formatDirty_ = true;
		}
	} else if (kind == ES_AUDIO) {
		if (es.adts) {
			if (dec_.isOpen() && aacMode_ == AAC_ADTS_IN)
				return;
			LOGI("audio config: ADTS AAC");
			asc_.clear();
			openAac(AAC_ADTS_IN);
			return;
		}
		if (es.dsi == asc_ && dec_.isOpen())
			return;
		asc_ = es.dsi;
		if (asc_.empty() || !parseAsc(asc_.data(), asc_.size(), &ascInfo_)) {
			LOGE("audio: no usable AudioSpecificConfig (%zu bytes)", asc_.size());
			sink_->error(ERR_AUDIO, "no AudioSpecificConfig");
			dec_.close();
			return;
		}
		LOGI("audio config: AOT %d %d Hz %d ch, ext AOT %d %d Hz", ascInfo_.aot,
		     ascInfo_.sampleRate, ascInfo_.channels, ascInfo_.extAot, ascInfo_.extSampleRate);
		uint8_t h[7];
		bool adtsOk = makeAdtsHeader(ascInfo_, 0, h);
		openAac(wantMode_ == AAC_ADTS && adtsOk ? AAC_ADTS : AAC_RAW);
	}
}

bool Pipeline::openAac(int mode)
{
	failRun_ = 0;
	adts_.clear();
	aacMode_ = mode;
	if (!dec_.open(VoDecoder::AAC)) {
		sink_->error(ERR_AUDIO, "cannot open the AAC/BSAC decoder");
		return false;
	}
	if (mode == AAC_ADTS_IN) {
		VO_U32 ft = VOAAC_FT_ADTS;
		dec_.setParam(VO_PID_AAC_FRAMETYPE, &ft, "FRAMETYPE=ADTS");
		LOGI("AAC decoder open, ADTS stream");
		return true;
	}
	if (mode == AAC_RAW) {
		VO_CODECBUFFER b = {};
		b.Buffer = asc_.data();
		b.Length = (VO_U32)asc_.size();
		dec_.setParam(VO_PID_COMMON_HEADDATA, &b, "HEADDATA");
	} else {
		/*
		 * 1 = ADTS: in the stock DecodeOneFrame the format 1 path calls
		 * ParseADTSHeader (and format 0 autodetects the 0xFFF sync anyway).
		 */
		VO_U32 ft = VOAAC_FT_ADTS;
		dec_.setParam(VO_PID_AAC_FRAMETYPE, &ft, "FRAMETYPE=ADTS");
	}
	LOGI("AAC decoder open, %s input", mode == AAC_RAW ? "raw+HEADDATA" : "ADTS");
	return true;
}

void Pipeline::onAccessUnit(EsKind kind, const uint8_t *p, size_t n, int64_t ptsUs, bool rap)
{
	if (pacer_)
		pacer_->pts(ptsUs);
	if (kind == ES_VIDEO)
		video(p, n, ptsUs, rap);
	else if (kind == ES_AUDIO)
		audioAu(p, n, ptsUs);
}

void Pipeline::video(const uint8_t *p, size_t n, int64_t ptsUs, bool rap)
{
	/*
	 * T-DMB AUs are normally Annex-B. A 4-byte length of 256..511 looks
	 * like a 00 00 01 start code, so an exact length-prefix chain wins.
	 */
	Bytes frame;
	if (!lengthToAnnexB(p, n, avc_.lengthSize, &frame)) {
		if (!isAnnexB(p, n)) {
			videoDropped_++;
			LOGW("video AU of %zu bytes: neither Annex-B nor %d-byte length prefixed", n,
			     avc_.lengthSize);
			return;
		}
		frame.assign(p, p + n);
	}

	bool idr = false;
	forEachNal(frame.data(), frame.size(), [&](const uint8_t *nal, size_t len) {
		int t = nalType(nal, hevc_);
		/* H.264: IDR 5, SPS 7, PPS 8; HEVC: IRAP 16..21, VPS 32, SPS 33, PPS 34 */
		if (hevc_ ? (t >= 16 && t <= 21) : t == 5) {
			idr = true;
		} else if (hevc_ && t == 32 && Bytes(nal, nal + len) != vps_) {
			vps_.assign(nal, nal + len);	/* in-band VPS */
			formatDirty_ = true;
		} else if (t == (hevc_ ? 33 : 7) && Bytes(nal, nal + len) != sps_) {
			sps_.assign(nal, nal + len);	/* in-band SPS */
			formatDirty_ = true;
		} else if (t == (hevc_ ? 34 : 8) && Bytes(nal, nal + len) != pps_) {
			pps_.assign(nal, nal + len);
			formatDirty_ = true;
		}
	});

	if (sps_.empty() || pps_.empty() || (hevc_ && vps_.empty())) {
		if (videoDropped_++ % 50 == 0)
			LOGW("video: no SPS/PPS yet, AU dropped");
		return;
	}
	/* start on a random access point; give up waiting after 3 s */
	bool key = idr || rap;
	if (!gotKey_) {
		if (firstVideoWall_ < 0)
			firstVideoWall_ = nowUs();
		if (!key && nowUs() - firstVideoWall_ < 3000000) {
			videoDropped_++;
			return;
		}
		gotKey_ = true;
	}
	if (formatDirty_) {
		int w = 0, h = 0;
		Bytes csd0, csd1;
		if (hevc_) {
			/* the size comes from the decoder output format */
			appendAnnexB(&csd0, vps_.data(), vps_.size());
			appendAnnexB(&csd0, sps_.data(), sps_.size());
			appendAnnexB(&csd0, pps_.data(), pps_.size());
		} else {
			if (!parseSpsSize(sps_.data(), sps_.size(), &w, &h))
				w = h = 0;
			appendAnnexB(&csd0, sps_.data(), sps_.size());
			appendAnnexB(&csd1, pps_.data(), pps_.size());
		}
		LOGI("video format %s %dx%d, csd %zu + %zu bytes", hevc_ ? "HEVC" : "H.264", w, h,
		     csd0.size(), csd1.size());
		sink_->videoFormat(hevc_, w, h, csd0, csd1);
		formatDirty_ = false;
	}

	if (ptsUs < 0) {
		ptsUs = lastVideoPts_ >= 0 ? lastVideoPts_ + videoStep_ : 0;
	} else if (lastVideoPts_ >= 0) {
		int64_t d = ptsUs - lastVideoPts_;
		if (d > 0 && d < 1000000)
			videoStep_ = d;
	}
	lastVideoPts_ = ptsUs;
	videoFrames_++;
	sink_->videoFrame(frame.data(), frame.size(), ptsUs, key);
}

void Pipeline::audioAu(const uint8_t *p, size_t n, int64_t ptsUs)
{
	if (!dec_.isOpen())
		return;
	audioAus_++;
	pendingPts_ = ptsUs;
	if (aacMode_ == AAC_ADTS_IN) {
		/*
		 * A PES of ADTS frames (13818-7 6.2.1: syncword 0xFFF,
		 * aac_frame_length in bits 30..42), one at a time: the decoder
		 * takes only part of a longer input. A frame may go on in the next
		 * PES, so the tail is kept. The PES PTS is that of the first frame
		 * starting in it; the others follow from the samples.
		 */
		size_t old = adts_.size();
		adts_.insert(adts_.end(), p, p + n);
		pendingPts_ = old ? -1 : ptsUs;
		size_t off = 0;
		while (off + 7 <= adts_.size()) {
			const uint8_t *f = adts_.data() + off;
			if (f[0] != 0xFF || (f[1] & 0xF6) != 0xF0) {
				off++;		/* lost sync (damaged PES): look for the next frame */
				continue;
			}
			size_t len = (size_t)(f[3] & 3) << 11 | f[4] << 3 | f[5] >> 5;
			if (len < 7) {
				off++;
				continue;
			}
			if (off + len > adts_.size())
				break;
			if (old && off >= old && ptsUs >= 0) {
				pendingPts_ = ptsUs;	/* the first frame of this PES */
				old = 0;
			}
			decodeResult(dec_.decode(f, len, this, 1));
			off += len;
		}
		adts_.erase(adts_.begin(), adts_.begin() + off);
		if (adts_.size() > 8192)	/* no frame is that long: garbage */
			adts_.clear();
	} else if (aacMode_ == AAC_ADTS) {
		uint8_t h[7];
		if (!makeAdtsHeader(ascInfo_, n, h))
			return;
		tmp_.assign(h, h + 7);
		tmp_.insert(tmp_.end(), p, p + n);
		decodeResult(dec_.decode(tmp_.data(), tmp_.size(), this, 1));
	} else {
		decodeResult(dec_.decode(p, n, this, 1));
	}
	pendingPts_ = -1;
}

void Pipeline::decodeResult(int frames)
{
	if (frames > 0) {
		failRun_ = 0;
		return;
	}
	failRun_++;
	if (type_ == TYPE_DMB && wantMode_ == AAC_AUTO && aacMode_ == AAC_RAW && failRun_ == 20) {
		uint8_t h[7];
		if (makeAdtsHeader(ascInfo_, 0, h)) {
			LOGW("AAC: 20 AUs without output in raw mode, trying ADTS");
			openAac(AAC_ADTS);
			return;
		}
	}
	if (failRun_ >= 50 && nowUs() - lastAudioErrorUs_ > 10000000) {
		lastAudioErrorUs_ = nowUs();
		sink_->error(ERR_AUDIO, "the audio decoder gives no output");
	}
}

void Pipeline::pcm(const int16_t *s, size_t bytes, int sampleRate, int channels)
{
	if (sampleRate != rate_ || channels != channels_) {
		rate_ = sampleRate;
		channels_ = channels;
		LOGI("audio format %d Hz %d ch", rate_, channels_);
		sink_->audioFormat(rate_, channels_);
	}
	/* the AU's own timestamp for its first frame, else continue from the samples */
	int64_t pts = pendingPts_ >= 0 ? pendingPts_ : nextAudioPts_;
	pendingPts_ = -1;
	if (type_ == TYPE_DAB && pacer_)
		pacer_->pts(pts);
	audioFrames_++;
	sink_->audioPcm((const uint8_t *)s, bytes, pts);
	nextAudioPts_ = pts + (int64_t)(bytes / (2 * channels)) * 1000000 / sampleRate;
}

/* ---- Player ---- */

bool Player::startTuner(Tuner *t, uint32_t freqKhz, int subchId, int type, int bitrateKbps, Sink *sink)
{
	stop();
	if (!t->start(freqKhz, subchId, type, bitrateKbps)) {
		delete sink;
		return false;
	}
	tuner_ = t;
	freq_ = freqKhz;
	subch_ = subchId;
	type_ = type;
	file_ = false;
	sink_ = sink;
	if (!spawn()) {
		t->stop();
		return false;
	}
	LOGI("playing %u kHz subch %d type %d %d kbit/s", freqKhz, subchId, type, bitrateKbps);
	return true;
}

bool Player::startFile(const char *path, int type, Sink *sink, bool pace)
{
	stop();
	if (access(path, R_OK)) {
		LOGE("%s: %s", path, strerror(errno));
		delete sink;
		return false;
	}
	tuner_ = nullptr;
	path_ = path;
	type_ = type;
	file_ = true;
	pace_ = pace;
	sink_ = sink;
	if (!spawn())
		return false;
	LOGI("playing file %s type %d%s", path, type, pace ? "" : " (not paced)");
	return true;
}

bool Player::spawn()
{
	stop_ = false;
	done_ = false;
	if (pthread_create(&thread_, nullptr, entry, this)) {
		LOGE("pthread_create failed");
		delete sink_;
		sink_ = nullptr;
		return false;
	}
	started_ = true;
	return true;
}

void Player::stop()
{
	if (!started_)
		return;
	stop_ = true;
	if (pthread_equal(pthread_self(), thread_)) {
		/* stop() from a Listener callback: the thread ends by itself, a later stop() joins it */
		LOGW("stop() called on the playback thread");
		return;
	}
	pthread_join(thread_, nullptr);
	started_ = false;
	if (tuner_)
		tuner_->stop();
	tuner_ = nullptr;
	delete sink_;
	sink_ = nullptr;
}

void *Player::entry(void *arg)
{
	static_cast<Player *>(arg)->run();
	return nullptr;
}

void Player::run()
{
	pthread_setname_np(pthread_self(), "tdmb-play");
	sink_->threadStart();
	{
		Pacer pacer(&stop_);
		Pipeline pl(sink_, type_, file_ && pace_ ? &pacer : nullptr);
		if (file_)
			runFile(pl);
		else
			runTuner(pl);
		pl.logStats();
	}	/* the decoders close here, still on this thread */
	sink_->threadStop();
	done_ = true;
}

void Player::runTuner(Pipeline &pl)
{
	const size_t cap = 64 * 1024;
	uint8_t *buf = new uint8_t[cap];
	int64_t lastData = nowUs(), lastStats = lastData;
	bool noSignal = false;
	while (!stop_) {
		int n = tuner_->read(buf, cap, 200);
		if (n < 0) {
			sink_->error(ERR_STREAM, "tuner read error");
			break;
		}
		bool got = false;
		forEachRecord(buf, n, [&](int type, int subch, const uint8_t *d, size_t len) {
			if (type != FC8080_RECORD_MSC || subch != subch_)
				return;
			got = true;
			pl.feed(d, len);
		});
		int64_t now = nowUs();
		if (got) {
			lastData = now;
			noSignal = false;
		} else if (!noSignal && now - lastData > 3000000) {
			noSignal = true;
			struct fc8080_signal s;
			tuner_->signal(&s);
			LOGW("no data for 3 s: locked %u level %u rssi %d", s.locked, s.level, s.rssi);
			sink_->error(ERR_NO_SIGNAL, "no signal");
		}
		if (now - lastStats > 10000000) {
			lastStats = now;
			pl.logStats();
		}
	}
	delete[] buf;
}

void Player::runFile(Pipeline &pl)
{
	int fd = open(path_.c_str(), O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		LOGE("%s: %s", path_.c_str(), strerror(errno));
		sink_->error(ERR_STREAM, "cannot open the file");
		return;
	}
	/* small reads keep the pacing smooth: 7 TS packets, or about one MP2 frame */
	const size_t chunk = type_ == TYPE_DMB ? 188 * 7 : 1024;
	uint8_t buf[188 * 7];
	int64_t lastStats = nowUs();
	while (!stop_) {
		ssize_t n = read(fd, buf, chunk);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			if (n < 0)
				LOGE("%s: %s", path_.c_str(), strerror(errno));
			pl.flush();
			sink_->error(ERR_STREAM, "end of file");
			break;
		}
		pl.feed(buf, (size_t)n);
		if (nowUs() - lastStats > 10000000) {
			lastStats = nowUs();
			pl.logStats();
		}
	}
	close(fd);
}

} // namespace tdmb
