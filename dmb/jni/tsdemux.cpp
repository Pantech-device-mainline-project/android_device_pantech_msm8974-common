/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "tsdemux.h"

#include <string.h>

#include "common.h"

namespace tdmb {

static const size_t kTsSize = 188;
static const size_t kMaxUnit = 2 * 1024 * 1024;	/* bound for PES / AU buffers */
static const int kAvcPesKey = 0x10000;

int64_t TsUnwrap::unwrap(uint64_t t, int bits)
{
	uint64_t mask = bits >= 64 ? ~0ULL : (1ULL << bits) - 1;
	t &= mask;
	if (!init) {
		init = true;
		ext = t;
		return (int64_t)ext;
	}
	int64_t d;
	if (bits >= 64) {
		d = (int64_t)(t - ext);
	} else {
		uint64_t diff = (t - (ext & mask)) & mask;
		d = diff > mask / 2 ? (int64_t)diff - (int64_t)(mask + 1) : (int64_t)diff;
	}
	ext += (uint64_t)d;
	return (int64_t)ext;
}

/* ticks at res Hz -> µs, without overflowing for 64-bit timestamps */
static int64_t ticksToUs(int64_t t, uint32_t res)
{
	if (!res)
		return -1;
	return t / res * 1000000 + t % res * 1000000 / res;
}

/* 13818-1 2.4.3.7: PTS / DTS, 33 bits in 5 bytes with marker bits */
static uint64_t readPts(const uint8_t *p)
{
	return (uint64_t)((p[0] >> 1) & 7) << 30 | (uint64_t)(rd16(p + 1) >> 1) << 15 | (rd16(p + 3) >> 1);
}

void TsDemux::reset()
{
	carry_.clear();
	pids_.clear();
	es_.clear();
	pmtPid_ = pmtVersion_ = pcrPid_ = program_ = -1;
	videoEs_ = audioEs_ = -1;
	pcrUnwrap_.reset();
	pesUnwrap_.reset();
	packets = errors = ccErrors = 0;
	pids_[0].type = PID_PAT;
	pids_[1].type = PID_CAT;
}

void TsDemux::push(const uint8_t *p, size_t n)
{
	if (pids_.empty()) {
		pids_[0].type = PID_PAT;
		pids_[1].type = PID_CAT;
	}
	carry_.insert(carry_.end(), p, p + n);
	size_t i = 0, size = carry_.size();
	uint8_t *b = carry_.data();
	bool lost = false;
	while (size - i >= kTsSize) {
		/* sync_byte 0x47; after a loss, also want the next packet's sync */
		if (b[i] != 0x47 || (lost && size - i > kTsSize && b[i + kTsSize] != 0x47)) {
			if (!lost)
				errors++;
			lost = true;
			i++;
			continue;
		}
		lost = false;
		if (l_->onTsPacket(b + i))
			packet(b + i);
		i += kTsSize;
	}
	carry_.erase(carry_.begin(), carry_.begin() + i);
}

void TsDemux::flush()
{
	for (auto &kv : pids_) {
		Pid &s = kv.second;
		if ((s.type == PID_SL_PES || s.type == PID_AVC_PES) && s.sync && !s.buf.empty())
			pesDone(s);
	}
}

/* Data of this PID was lost: drop the unit being assembled, and the AU it was part of. */
void TsDemux::lost(Pid &s)
{
	s.sync = false;
	s.buf.clear();
	if (s.type == PID_SL_PES || s.type == PID_SL_SECTION) {
		auto e = es_.find(s.esId);
		if (e != es_.end() && e->second.inAu) {
			e->second.inAu = false;
			e->second.au.clear();
		}
	}
}

void TsDemux::packet(const uint8_t *p)
{
	packets++;
	bool tei = p[1] & 0x80, pusi = p[1] & 0x40;
	int pid = (p[1] & 0x1F) << 8 | p[2];
	int afc = (p[3] >> 4) & 3, cc = p[3] & 0x0F;
	if (pid == 0x1FFF)
		return;

	auto it = pids_.find(pid);
	if (tei) {
		/*
		 * 2.4.3.3: at least one uncorrectable bit error in the packet. The
		 * tables are dropped (their CRC would fail anyway), but the media
		 * goes on: a weak signal has errors in most large video AUs, and a
		 * decoder conceals a damaged frame better than a missing one.
		 */
		errors++;
		if (it == pids_.end())
			return;
		if (!isPes(it->second)) {
			lost(it->second);
			return;
		}
	}
	if (afc == 0)		/* reserved: discard (2.4.3.3) */
		return;

	size_t off = 4;
	bool discontinuity = false;
	if (afc & 2) {
		size_t alen = p[4];
		if (alen > (afc & 1 ? 182u : 183u)) {
			errors++;
			return;
		}
		if (alen > 0) {
			uint8_t flags = p[5];
			discontinuity = flags & 0x80;
			if ((flags & 0x10) && alen >= 7 && pid == pcrPid_) {
				/* 2.4.3.5: program_clock_reference_base(33), reserved(6), extension(9) */
				uint64_t base = (uint64_t)p[6] << 25 | (uint64_t)p[7] << 17 | p[8] << 9 |
						p[9] << 1 | p[10] >> 7;
				if (discontinuity)
					pcrUnwrap_.reset();
				l_->onPcr(pcrUnwrap_.unwrap(base, 33) * 100 / 9);
			}
		}
		off = 5 + alen;
	}
	if (!(afc & 1) || it == pids_.end())	/* no payload: the CC does not count */
		return;

	Pid &s = it->second;
	/* 2.4.3.3 continuity_counter: +1 per payload packet; one duplicate allowed */
	if (s.cc >= 0 && !discontinuity) {
		if (cc == s.cc)
			return;
		if (cc != ((s.cc + 1) & 0x0F)) {
			ccErrors++;
			if (isPes(s))
				s.damaged = true;	/* keep what is left of the unit */
			else
				lost(s);
		}
	}
	s.cc = cc;

	const uint8_t *d = p + off;
	size_t n = kTsSize - off;
	switch (s.type) {
	case PID_PAT:
	case PID_CAT:
	case PID_PMT:
	case PID_SL_SECTION:
		sectionData(s, d, n, pusi);
		break;
	case PID_SL_PES:
	case PID_AVC_PES:
		if (pusi) {
			if (s.sync && !s.buf.empty())
				pesDone(s);	/* unbounded PES (PES_packet_length 0) ends here */
			s.buf.assign(d, d + n);
			s.sync = true;
			s.damaged = tei;
		} else if (s.sync) {
			if (tei)
				s.damaged = true;
			if (s.buf.size() + n > kMaxUnit) {
				errors++;
				s.sync = false;
				s.buf.clear();
				break;
			}
			s.buf.insert(s.buf.end(), d, d + n);
		}
		if (s.sync && s.buf.size() >= 6) {
			size_t len = rd16(&s.buf[4]);
			if (len && s.buf.size() >= 6 + len) {
				s.buf.resize(6 + len);
				pesDone(s);
			}
		}
		break;
	default:
		break;
	}
}

/* 2.4.4.1 pointer_field and section reassembly over packets */
void TsDemux::sectionData(Pid &s, const uint8_t *p, size_t n, bool pusi)
{
	if (pusi) {
		size_t ptr = p[0];
		p++, n--;
		if (ptr > n) {
			errors++;
			s.sync = false;
			s.buf.clear();
			return;
		}
		if (s.sync && !s.buf.empty())
			s.buf.insert(s.buf.end(), p, p + ptr);
		else
			s.buf.clear();
		/* finish the old section with the bytes before the pointer, then start anew */
		while (s.buf.size() >= 3) {
			size_t len = 3 + ((s.buf[1] & 0x0F) << 8 | s.buf[2]);
			if (s.buf[0] == 0xFF || s.buf.size() < len)
				break;
			section(s, s.buf.data(), len);
			s.buf.erase(s.buf.begin(), s.buf.begin() + len);
		}
		s.buf.assign(p + ptr, p + n);
		s.sync = true;
	} else if (s.sync) {
		if (s.buf.size() + n > 65536) {
			s.sync = false;
			s.buf.clear();
			return;
		}
		s.buf.insert(s.buf.end(), p, p + n);
	} else {
		return;
	}
	while (s.buf.size() >= 3) {
		if (s.buf[0] == 0xFF) {		/* stuffing to the end of the packet */
			s.buf.clear();
			break;
		}
		size_t len = 3 + ((s.buf[1] & 0x0F) << 8 | s.buf[2]);
		if (s.buf.size() < len)
			break;
		std::vector<uint8_t> sec(s.buf.begin(), s.buf.begin() + len);
		s.buf.erase(s.buf.begin(), s.buf.begin() + len);
		section(s, sec.data(), sec.size());	/* may reset pids_ entries but not s */
	}
}

void TsDemux::section(Pid &s, const uint8_t *p, size_t n)
{
	int tid = p[0];
	/* every table handled here uses the long syntax with a CRC_32 (2.4.4.10, 2.4.4.8) */
	if (n < 12 || !(p[1] & 0x80) || crc32Mpeg(p, n) != 0) {
		errors++;
		return;
	}
	if (!(p[5] & 1))	/* current_next_indicator */
		return;
	if (s.type == PID_PAT && tid == 0x00) {
		pat(p, n);
	} else if (s.type == PID_CAT && tid == 0x01) {
		l_->onCatSection(p, n);
	} else if (s.type == PID_PMT && tid == 0x02) {
		pmt(p, n);
		l_->onPmtSection(p, n);
	} else if (s.type == PID_SL_SECTION && (tid == 0x04 || tid == 0x05)) {
		/*
		 * 2.4.4.12 ISO_IEC_14496_section: 0x04 scene description, 0x05
		 * object descriptor. The section payload between the 8-byte header
		 * and the CRC_32 is one SL packet.
		 */
		auto e = es_.find(s.esId);
		if (e != es_.end() && e->second.known)
			slPacket(e->second, p + 8, n - 12, -1, false);
	}
}

void TsDemux::pat(const uint8_t *p, size_t n)
{
	for (size_t off = 8; off + 4 <= n - 4; off += 4) {
		int prog = rd16(p + off), pid = rd16(p + off + 2) & 0x1FFF;
		if (prog == 0)		/* network_PID */
			continue;
		if (program_ == prog && pmtPid_ == pid)
			return;
		/* the first program: a T-DMB subchannel carries one */
		if (pmtPid_ >= 0 && pmtPid_ != pid)
			pids_.erase(pmtPid_);
		LOGI("PAT: program %d, PMT PID 0x%x", prog, pid);
		program_ = prog;
		pmtPid_ = pid;
		pmtVersion_ = -1;
		pids_[pid].type = PID_PMT;
		return;
	}
}

void TsDemux::pmt(const uint8_t *p, size_t n)
{
	int prog = rd16(p + 3), version = (p[5] >> 1) & 0x1F;
	if (prog != program_ || version == pmtVersion_)
		return;
	pmtVersion_ = version;
	pcrPid_ = rd16(p + 8) & 0x1FFF;
	size_t piLen = rd16(p + 10) & 0x0FFF, end = n - 4;
	size_t off = 12;
	if (off + piLen > end)
		return;
	LOGI("PMT: version %d, PCR PID 0x%x", version, pcrPid_);

	/* forget the elementary PIDs of the old version */
	for (auto it = pids_.begin(); it != pids_.end();) {
		if (it->second.type != PID_PAT && it->second.type != PID_CAT && it->second.type != PID_PMT)
			it = pids_.erase(it);
		else
			++it;
	}

	/* program_info: 2.6.40 IOD_descriptor: Scope_of_IOD_label(8), IOD_label(8), IOD */
	for (size_t o = off; o + 2 <= off + piLen;) {
		int tag = p[o], len = p[o + 1];
		if (o + 2 + len > off + piLen)
			break;
		if (tag == 0x1D && len > 2) {
			std::vector<EsDesc> v;
			if (parseIod(p + o + 4, len - 2, &v))
				addEsDescs(v);
		}
		o += 2 + len;
	}
	off += piLen;

	while (off + 5 <= end) {
		int st = p[off], pid = rd16(p + off + 1) & 0x1FFF;
		size_t esLen = rd16(p + off + 3) & 0x0FFF;
		off += 5;
		if (off + esLen > end)
			break;
		int esId = -1;
		for (size_t o = off; o + 2 <= off + esLen;) {
			int tag = p[o], len = p[o + 1];
			if (o + 2 + len > off + esLen)
				break;
			if (tag == 0x1E && len >= 2)	/* 2.6.42 SL_descriptor: ES_ID(16) */
				esId = rd16(p + o + 2);
			o += 2 + len;
		}
		off += esLen;

		PidType type = PID_NONE;
		if (st == 0x12 && esId >= 0)
			type = PID_SL_PES;
		else if (st == 0x13 && esId >= 0)
			type = PID_SL_SECTION;
		else if (st == 0x1B || st == 0x24 || st == 0x0F)	/* plain H.264 / HEVC / ADTS PES */
			type = PID_AVC_PES;
		LOGI("PMT: PID 0x%x stream_type 0x%02x ES_ID %d%s", pid, st, esId,
		     type == PID_NONE ? " (ignored)" : "");
		if (type == PID_NONE || pid == pmtPid_ || pid == 0)
			continue;
		Pid &s = pids_[pid];
		s.type = type;
		s.pid = pid;
		s.esId = (uint16_t)(esId < 0 ? 0 : esId);
		if (type == PID_AVC_PES) {
			Es &e = es_[kAvcPesKey + pid];
			e.key = kAvcPesKey + pid;
			e.known = true;
			if (st == 0x0F) {
				e.kind = ES_AUDIO;
				e.desc.oti = OTI_MP4A;
				e.desc.streamType = ST_AUDIO;
				e.desc.adts = true;
			} else {
				e.kind = ES_VIDEO;
				e.desc.oti = st == 0x24 ? OTI_HEVC : OTI_AVC;
				e.desc.streamType = ST_VISUAL;
			}
		}
	}
}

EsKind TsDemux::kindOf(const EsDesc &d)
{
	if (d.streamType == ST_OD)
		return ES_OD;
	if (d.streamType == ST_SCENE)
		return ES_SCENE;
	/* HEVC: the HD services since 2015 (1280x720, ISO/IEC 14496-1 OTI 0x23) */
	if (d.streamType == ST_VISUAL && (d.oti == OTI_AVC || d.oti == OTI_HEVC))
		return ES_VIDEO;
	if (d.streamType == ST_AUDIO && d.oti == OTI_MP4A)
		return ES_AUDIO;
	return ES_OTHER;
}

void TsDemux::addEsDescs(const std::vector<EsDesc> &v)
{
	for (const EsDesc &d : v) {
		if (!d.hasDecConfig || !d.sl.valid) {
			LOGW("ES_ID %d: no DecoderConfig or SLConfig, skipped", d.esId);
			continue;
		}
		Es &e = es_[d.esId];
		const SLConfig &a = e.desc.sl, &b = d.sl;
		bool same = e.known && e.desc.oti == d.oti && e.desc.streamType == d.streamType &&
			    e.desc.dsi == d.dsi && a.predefined == b.predefined &&
			    a.useAUStart == b.useAUStart && a.useAUEnd == b.useAUEnd &&
			    a.useTimeStamps == b.useTimeStamps && a.tsRes == b.tsRes &&
			    a.tsLen == b.tsLen && a.auLen == b.auLen && a.ocrLen == b.ocrLen;
		if (same)
			continue;
		e.key = d.esId;
		e.desc = d;
		e.kind = kindOf(d);
		e.known = true;
		e.inAu = false;
		e.au.clear();
		e.prevEnd = true;
		LOGI("ES_ID %d: streamType %d OTI 0x%02x DSI %zu bytes, SL predef %d start %d end %d "
		     "ts %d (%u Hz, %d bits) aulen %d", d.esId, d.streamType, d.oti, d.dsi.size(),
		     b.predefined, b.useAUStart, b.useAUEnd, b.useTimeStamps, b.tsRes, b.tsLen, b.auLen);
		if ((e.kind == ES_VIDEO && videoEs_ == d.esId) || (e.kind == ES_AUDIO && audioEs_ == d.esId))
			l_->onEsConfig(e.kind, e.desc);
	}
}

void TsDemux::pesDone(Pid &s)
{
	std::vector<uint8_t> buf;
	buf.swap(s.buf);
	s.sync = false;
	bool damaged = s.damaged;
	s.damaged = false;
	const uint8_t *p = buf.data();
	size_t n = buf.size();

	/* 2.4.3.6 PES packet */
	if (n < 9 || p[0] || p[1] || p[2] != 1) {
		errors++;
		return;
	}
	int sid = p[3];
	size_t len = rd16(p + 4);
	if (len && 6 + len < n)
		n = 6 + len;
	int64_t ptsUs = -1;
	size_t off = 6;
	if (sid != 0xBC && sid != 0xBE && sid != 0xBF && sid != 0xF0 && sid != 0xF1 &&
	    sid != 0xFF && sid != 0xF2 && sid != 0xF8) {
		size_t hlen = p[8];
		off = 9 + hlen;
		if (off > n) {
			errors++;
			return;
		}
		if ((p[7] & 0x80) && hlen >= 5)	/* PTS_DTS_flags '10' or '11' */
			ptsUs = pesUnwrap_.unwrap(readPts(p + 9), 33) * 100 / 9;
	}

	if (s.type == PID_AVC_PES) {
		auto e = es_.find(kAvcPesKey + s.pid);
		if (e == es_.end())
			return;
		Es &es = e->second;
		es.au.assign(p + off, p + n);
		es.auPts = ptsUs;
		es.auRap = false;
		es.auDamaged = damaged;
		auDone(es);
		return;
	}
	auto e = es_.find(s.esId);
	if (e == es_.end() || !e->second.known)
		return;		/* SLConfig not known yet (OD not received) */
	slPacket(e->second, p + off, n - off, ptsUs, damaged);
}

void TsDemux::slPacket(Es &es, const uint8_t *p, size_t n, int64_t pesPtsUs, bool damaged)
{
	const SLConfig &sl = es.desc.sl;
	SLHeader h;
	if (!parseSLHeader(sl, p, n, es.prevEnd, &h) || h.size > n) {
		errors++;
		es.inAu = false;
		es.au.clear();
		return;
	}
	if (h.idle || h.paddingOnly)
		return;
	p += h.size;
	n -= h.size;

	if (h.auStart) {
		if (es.inAu) {
			/* with an end flag in use an AU without its end is broken */
			if (!sl.useAUEnd)
				auDone(es);
			else
				errors++;
		}
		es.au.assign(p, p + n);
		es.inAu = true;
		es.auDamaged = damaged;
		es.auRap = h.rap;
		es.auPts = -1;
		/* 7.3.2.4.2: CTS = DTS when only one is sent */
		if (h.hasCts || h.hasDts)
			es.auPts = ticksToUs(es.unwrap.unwrap(h.hasCts ? h.cts : h.dts, sl.tsLen), sl.tsRes);
		else if (pesPtsUs >= 0)
			es.auPts = pesPtsUs;
	} else {
		if (!es.inAu)
			return;		/* lost the start */
		if (es.au.size() + n > kMaxUnit) {
			es.inAu = false;
			es.au.clear();
			errors++;
			return;
		}
		es.au.insert(es.au.end(), p, p + n);
		es.auDamaged |= damaged;
	}
	es.prevEnd = h.auEnd;
	if (h.auEnd || (h.hasAuLength && h.auLength && es.au.size() >= h.auLength))
		auDone(es);
}

void TsDemux::auDone(Es &es)
{
	es.inAu = false;
	std::vector<uint8_t> au;
	au.swap(es.au);
	if (au.empty())
		return;

	int key = es.key;
	switch (es.kind) {
	case ES_OD: {
		std::vector<EsDesc> v;
		if (parseOdCommands(au.data(), au.size(), &v))
			addEsDescs(v);
		break;
	}
	case ES_VIDEO:
	case ES_AUDIO: {
		if (es.auDamaged) {
			damagedAus++;
			/*
			 * A damaged raw audio AU decodes to noise (or upsets the decoder):
			 * skip it. An ADTS PES holds several frames and the decoder finds
			 * the next sync word by itself: keep it.
			 */
			if (es.kind == ES_AUDIO && !es.desc.adts)
				break;
		}
		int &sel = es.kind == ES_VIDEO ? videoEs_ : audioEs_;
		if (sel < 0) {
			sel = key;
			LOGI("selected %s ES %d", es.kind == ES_VIDEO ? "video" : "audio", key);
			l_->onEsConfig(es.kind, es.desc);
		}
		if (sel == key)
			l_->onAccessUnit(es.kind, au.data(), au.size(), es.auPts, es.auRap);
		break;
	}
	default:
		break;		/* BIFS and others are not needed */
	}
}

} // namespace tdmb
