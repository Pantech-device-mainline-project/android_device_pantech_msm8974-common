/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * MPEG-2 TS demux for T-DMB (TTA TTAS.KO-07.0026): PAT/PMT (ISO/IEC 13818-1
 * 2.4.4), the MPEG-4 Systems carriage of 13818-1 2.11 (IOD_descriptor,
 * SL_descriptor, SL packets in PES = stream_type 0x12 and in 14496 sections
 * = stream_type 0x13) and access unit reassembly. Plain H.264 PES
 * (stream_type 0x1B) is taken as well.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <vector>

#include "mp4sys.h"

namespace tdmb {

enum EsKind { ES_OTHER, ES_VIDEO, ES_AUDIO, ES_OD, ES_SCENE };

class DemuxListener {
public:
	virtual ~DemuxListener() {}
	/* A program clock reference, µs (unwrapped). */
	virtual void onPcr(int64_t us) { (void)us; }
	/* The decoder config of the selected audio or video stream is known or changed. */
	virtual void onEsConfig(EsKind kind, const EsDesc &es) = 0;
	/* One access unit of the selected audio or video stream. ptsUs < 0: unknown. */
	virtual void onAccessUnit(EsKind kind, const uint8_t *p, size_t n, int64_t ptsUs, bool rap) = 0;
	/* Each TS packet before it is demuxed; may change it. False: drop it. */
	virtual bool onTsPacket(uint8_t *pkt) { (void)pkt; return true; }
	/* Each valid CAT / PMT section, for the CAS. */
	virtual void onCatSection(const uint8_t *p, size_t n) { (void)p; (void)n; }
	virtual void onPmtSection(const uint8_t *p, size_t n) { (void)p; (void)n; }
};

/* Extends an N-bit timestamp to 64 bits by following its wraps. */
struct TsUnwrap {
	bool init = false;
	uint64_t ext = 0;
	int64_t unwrap(uint64_t t, int bits);
	void reset() { init = false; }
};

class TsDemux {
public:
	explicit TsDemux(DemuxListener *l) : l_(l) {}
	void reset();
	/* Any amount of TS bytes; packet alignment is found and kept. */
	void push(const uint8_t *p, size_t n);
	/* End of input: completes the PES packets left open (PES_packet_length 0). */
	void flush();

	int packets = 0, errors = 0, ccErrors = 0, damagedAus = 0;

private:
	enum PidType { PID_NONE, PID_PAT, PID_CAT, PID_PMT, PID_SL_PES, PID_SL_SECTION, PID_AVC_PES };
	struct Pid {
		PidType type = PID_NONE;
		int cc = -1;
		bool sync = false;	/* buffer holds the start of a unit */
		bool damaged = false;	/* the unit in buf has errored or missing packets */
		std::vector<uint8_t> buf;
		uint16_t esId = 0;	/* from the SL_descriptor */
		int pid = -1;
	};
	struct Es {
		int key = -1;		/* es_ map key */
		EsDesc desc;
		bool known = false;	/* ES_Descriptor seen */
		EsKind kind = ES_OTHER;
		/* AU assembly */
		std::vector<uint8_t> au;
		bool inAu = false, auRap = false, prevEnd = true;
		bool auDamaged = false;
		int64_t auPts = -1;
		TsUnwrap unwrap;
	};

	void packet(const uint8_t *p);
	void lost(Pid &s);
	static bool isPes(const Pid &s) { return s.type == PID_SL_PES || s.type == PID_AVC_PES; }
	void sectionData(Pid &pid, const uint8_t *p, size_t n, bool pusi);
	void section(Pid &pid, const uint8_t *p, size_t n);
	void pat(const uint8_t *p, size_t n);
	void pmt(const uint8_t *p, size_t n);
	void pesDone(Pid &pid);
	void slPacket(Es &es, const uint8_t *p, size_t n, int64_t pesPtsUs, bool damaged);
	void auDone(Es &es);
	void addEsDescs(const std::vector<EsDesc> &v);
	static EsKind kindOf(const EsDesc &d);
	bool selected(Es &es);

	DemuxListener *l_;
	std::vector<uint8_t> carry_;
	std::map<int, Pid> pids_;
	std::map<int, Es> es_;		/* by ES_ID; plain AVC PES uses 0x10000 + PID */
	int pmtPid_ = -1, pmtVersion_ = -1, pcrPid_ = -1, program_ = -1;
	int videoEs_ = -1, audioEs_ = -1;
	TsUnwrap pcrUnwrap_, pesUnwrap_;
};

} // namespace tdmb
