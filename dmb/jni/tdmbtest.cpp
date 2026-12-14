/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * tdmbtest: the native T-DMB engine from the shell.
 *
 *   tdmbtest scan [-t ms] [CH|kHz ...]        scan (all 21 channels by default)
 *   tdmbtest play CH|kHz SUBCH TYPE [KBPS]    play a service (TYPE 1 DAB, 2 DMB)
 *   tdmbtest file PATH TYPE                   play a TS (2) or MP2 (1) file
 *   tdmbtest signal [CH|kHz]                  signal quality
 * options for play/file:
 *   -s SECONDS   stop after (default 20; 0 = until the end / Ctrl-C)
 *   -o PREFIX    write PREFIX.wav and PREFIX.h264 (default /data/local/tmp/tdmb)
 *   -a MODE      AAC input mode raw|adts|auto
 *   -n           file: do not pace at real time
 *   -q           no engine log on stderr (logcat only)
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "common.h"
#include "fic.h"
#include "player.h"
#include "tuner.h"

using namespace tdmb;

static const struct { const char *name; uint32_t khz; } kChannels[] = {
	{"7A", 175280}, {"7B", 177008}, {"7C", 178736}, {"8A", 181280}, {"8B", 183008},
	{"8C", 184736}, {"9A", 187280}, {"9B", 189008}, {"9C", 190736}, {"10A", 193280},
	{"10B", 195008}, {"10C", 196736}, {"11A", 199280}, {"11B", 201008}, {"11C", 202736},
	{"12A", 205280}, {"12B", 207008}, {"12C", 208736}, {"13A", 211280}, {"13B", 213008},
	{"13C", 214736},
};

static volatile sig_atomic_t g_quit;

static void onSignal(int) { g_quit = 1; }

static uint32_t channelKhz(const char *s)
{
	for (auto &c : kChannels)
		if (!strcasecmp(s, c.name))
			return c.khz;
	return (uint32_t)strtoul(s, nullptr, 10);
}

static const char *channelName(uint32_t khz)
{
	for (auto &c : kChannels)
		if (c.khz == khz)
			return c.name;
	return "?";
}

/* Labels are EUC-KR: print ASCII as is, the rest as \xNN, and the raw hex. */
static std::string labelText(const uint8_t *l, bool has)
{
	if (!has)
		return "(no label)";
	std::string s = "\"";
	char tmp[8];
	for (int i = 0; i < 16; i++) {
		if (l[i] >= 0x20 && l[i] < 0x7F) {
			s += (char)l[i];
		} else {
			snprintf(tmp, sizeof(tmp), "\\x%02x", l[i]);
			s += tmp;
		}
	}
	s += "\" [";
	for (int i = 0; i < 16; i++) {
		snprintf(tmp, sizeof(tmp), "%02x", l[i]);
		s += tmp;
	}
	return s + "]";
}

static int cmdScan(int argc, char **argv)
{
	int timeoutMs = 6000, opt;
	while ((opt = getopt(argc, argv, "t:q")) != -1) {
		if (opt == 't')
			timeoutMs = atoi(optarg);
		else if (opt == 'q')
			g_logToStderr = false;
	}
	std::vector<uint32_t> freqs;
	for (int i = optind; i < argc; i++)
		freqs.push_back(channelKhz(argv[i]));
	if (freqs.empty())
		for (auto &c : kChannels)
			freqs.push_back(c.khz);

	Tuner t;
	if (!t.open())
		return 1;
	int found = 0;
	for (uint32_t f : freqs) {
		if (g_quit)
			break;
		FicParser fic;
		if (!scanEnsemble(t, f, timeoutMs, &fic)) {
			printf("%-4s %u: no lock\n", channelName(f), f);
			continue;
		}
		struct fc8080_signal s;
		t.signal(&s);
		printf("%-4s %u: EId 0x%04x %s  (FIBs %d ok %d bad, level %u rssi %d pcber %u)\n",
		       channelName(f), f, fic.eid, labelText(fic.label, fic.haveLabel).c_str(),
		       fic.fibsOk, fic.fibsBad, s.level, s.rssi, s.pcber);
		for (auto &sv : fic.services) {
			int br = sv.subchId >= 0 ? fic.subch[sv.subchId].bitrate : 0;
			static const char *kType[] = {"-", "radio", "tv", "data"};
			printf("    SId 0x%0*x %-5s subch %2d %3d kbit/s  TMId %d ty %2d  %s\n",
			       sv.sid32 ? 8 : 4, sv.sid, kType[sv.type()], sv.subchId, br, sv.tmid,
			       sv.ty, labelText(sv.label, sv.hasLabel).c_str());
		}
		found++;
	}
	printf("%d ensemble(s)\n", found);
	return 0;
}

/* Writes the decoded PCM to a .wav and the H.264 to a .h264 (Annex-B) */
class FileSink : public Sink {
public:
	explicit FileSink(const std::string &prefix) : prefix_(prefix) {}
	~FileSink() override
	{
		if (wav_) {
			/* RIFF chunk size and data chunk size */
			uint32_t riff = 36 + pcmBytes_, data = pcmBytes_;
			fseek(wav_, 4, SEEK_SET);
			fwrite(&riff, 4, 1, wav_);
			fseek(wav_, 40, SEEK_SET);
			fwrite(&data, 4, 1, wav_);
			fclose(wav_);
		}
		if (h264_)
			fclose(h264_);
		printf("video: %u frames (%u key), %lld..%lld us -> %s.h264\n", frames_, keys_,
		       (long long)firstV_, (long long)lastV_, prefix_.c_str());
		printf("audio: %u buffers, %u bytes, %lld..%lld us -> %s.wav\n", pcmBufs_, pcmBytes_,
		       (long long)firstA_, (long long)lastA_, prefix_.c_str());
	}
	void videoFormat(bool hevc, int w, int h, const Bytes &csd0, const Bytes &csd1) override
	{
		printf("onVideoFormat %s %dx%d csd %zu + %zu\n", hevc ? "HEVC" : "H.264", w, h,
		       csd0.size(), csd1.size());
		if (!h264_ && !(h264_ = fopen((prefix_ + ".h264").c_str(), "wb")))
			perror("h264");
		if (h264_) {
			fwrite(csd0.data(), 1, csd0.size(), h264_);
			fwrite(csd1.data(), 1, csd1.size(), h264_);
		}
	}
	void videoFrame(const uint8_t *p, size_t n, int64_t pts, bool key) override
	{
		if (frames_ < 5 || (key && keys_ < 5))
			printf("onVideoFrame %zu bytes pts %lld%s\n", n, (long long)pts, key ? " key" : "");
		if (!frames_)
			firstV_ = pts;
		lastV_ = pts;
		frames_++;
		keys_ += key;
		if (h264_)
			fwrite(p, 1, n, h264_);
	}
	void audioFormat(int rate, int ch) override
	{
		printf("onAudioFormat %d Hz %d ch\n", rate, ch);
		if (wav_) {
			if (rate != rate_ || ch != ch_)
				printf("  (format change: %s.wav keeps %d Hz %d ch)\n", prefix_.c_str(), rate_, ch_);
			return;
		}
		rate_ = rate;
		ch_ = ch;
		if (!(wav_ = fopen((prefix_ + ".wav").c_str(), "wb"))) {
			perror("wav");
			return;
		}
		/* canonical 44-byte PCM WAVE header; sizes patched at the end */
		uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E',
				 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0};
		uint16_t channels = (uint16_t)ch, align = (uint16_t)(ch * 2), bits = 16;
		uint32_t sr = (uint32_t)rate, byteRate = (uint32_t)rate * ch * 2;
		memcpy(h + 22, &channels, 2);
		memcpy(h + 24, &sr, 4);
		memcpy(h + 28, &byteRate, 4);
		memcpy(h + 32, &align, 2);
		memcpy(h + 34, &bits, 2);
		memcpy(h + 36, "data", 4);
		fwrite(h, 1, sizeof(h), wav_);
	}
	void audioPcm(const uint8_t *p, size_t n, int64_t pts) override
	{
		if (pcmBufs_ < 5)
			printf("onAudioPcm %zu bytes pts %lld\n", n, (long long)pts);
		if (!pcmBufs_)
			firstA_ = pts;
		lastA_ = pts;
		pcmBufs_++;
		pcmBytes_ += (uint32_t)n;
		if (wav_)
			fwrite(p, 1, n, wav_);
	}
	void error(int code, const char *msg) override { printf("onError %d: %s\n", code, msg); }

private:
	std::string prefix_;
	FILE *wav_ = nullptr, *h264_ = nullptr;
	int rate_ = 0, ch_ = 0;
	unsigned frames_ = 0, keys_ = 0, pcmBufs_ = 0;
	uint32_t pcmBytes_ = 0;
	int64_t firstV_ = 0, lastV_ = 0, firstA_ = 0, lastA_ = 0;
};

static int cmdPlay(int argc, char **argv, bool file)
{
	int secs = 20, opt;
	bool pace = true;
	std::string prefix = "/data/local/tmp/tdmb";
	while ((opt = getopt(argc, argv, "s:o:a:nq")) != -1) {
		switch (opt) {
		case 's': secs = atoi(optarg); break;
		case 'o': prefix = optarg; break;
		case 'n': pace = false; break;
		case 'q': g_logToStderr = false; break;
		case 'a':
			g_aacMode = !strcmp(optarg, "raw") ? AAC_RAW :
				    !strcmp(optarg, "adts") ? AAC_ADTS : AAC_AUTO;
			break;
		default: return 2;
		}
	}
	argc -= optind;
	argv += optind;

	Tuner t;
	Player player;
	if (file) {
		if (argc < 2)
			return 2;
		if (!player.startFile(argv[0], atoi(argv[1]), new FileSink(prefix), pace))
			return 1;
	} else {
		if (argc < 3)
			return 2;
		uint32_t khz = channelKhz(argv[0]);
		if (!t.open())
			return 1;
		if (!player.startTuner(&t, khz, atoi(argv[1]), atoi(argv[2]), argc > 3 ? atoi(argv[3]) : 0,
				       new FileSink(prefix)))
			return 1;
	}
	int64_t end = nowUs() + (int64_t)secs * 1000000;
	while (!g_quit && player.running() && (secs <= 0 || nowUs() < end))
		usleep(100000);
	player.stop();
	return 0;
}

static int cmdSignal(int argc, char **argv)
{
	Tuner t;
	if (!t.open())
		return 1;
	if (argc > 1) {
		bool locked;
		t.tune(channelKhz(argv[1]), &locked);
		printf("tune: locked %d\n", locked);
	}
	struct fc8080_signal s;
	if (!t.signal(&s))
		return 1;
	printf("locked %u pcber %u rsber %u rssi %d level %u dropped %u\n", s.locked, s.pcber,
	       s.rsber, s.rssi, s.level, s.dropped);
	return 0;
}

static void usage()
{
	fprintf(stderr,
		"usage: tdmbtest scan [-t ms] [CH|kHz ...]\n"
		"       tdmbtest play [-s secs] [-o prefix] [-a raw|adts|auto] CH|kHz SUBCH TYPE [KBPS]\n"
		"       tdmbtest file [-s secs] [-o prefix] [-a raw|adts|auto] [-n] PATH TYPE\n"
		"       tdmbtest signal [CH|kHz]\n"
		"TYPE: 1 DAB radio (MP2), 2 DMB TV (TS). Output: PREFIX.wav, PREFIX.h264\n"
		"(default /data/local/tmp/tdmb). The VisualOn libs are dlopen()ed by name,\n"
		"then from $TDMB_VO_DIR, /data/local/tmp, /system/app/Dmb/lib/arm, ...\n");
}

int main(int argc, char **argv)
{
	g_logToStderr = true;
	setvbuf(stdout, nullptr, _IOLBF, 0);
	signal(SIGINT, onSignal);
	signal(SIGTERM, onSignal);
	if (argc < 2) {
		usage();
		return 2;
	}
	const char *cmd = argv[1];
	int r = 2;
	if (!strcmp(cmd, "scan"))
		r = cmdScan(argc - 1, argv + 1);
	else if (!strcmp(cmd, "play"))
		r = cmdPlay(argc - 1, argv + 1, false);
	else if (!strcmp(cmd, "file"))
		r = cmdPlay(argc - 1, argv + 1, true);
	else if (!strcmp(cmd, "signal"))
		r = cmdSignal(argc - 1, argv + 1);
	if (r == 2)
		usage();
	return r;
}
