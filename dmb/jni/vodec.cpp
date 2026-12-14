/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "vodec.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "common.h"

namespace tdmb {

/*
 * The blobs are 32-bit ARM EABI: a VO_S64 is 8-byte aligned, so
 * VO_CODECBUFFER is {Buffer @0, Length @4, pad, Time @8}, 16 bytes.
 */
#if defined(__arm__)
static_assert(offsetof(VO_CODECBUFFER, Time) == 8 && sizeof(VO_CODECBUFFER) == 16, "VO_CODECBUFFER");
static_assert(sizeof(VO_AUDIO_OUTPUTINFO) == 20, "VO_AUDIO_OUTPUTINFO");
static_assert(sizeof(VO_CODEC_INIT_USERDATA) == 16, "VO_CODEC_INIT_USERDATA");
static_assert(sizeof(VO_MEM_INFO) == 16 && sizeof(VO_MEM_OPERATOR) == 28, "VO_MEM");
#endif

/*
 * VO_MEM_OPERATOR for VO_IMF_USERMEMOPERATOR (voMem.h): the stock Init looks
 * at memflag & 0xF (0 = user operator in memData).
 */
static VO_U32 memAlloc(VO_S32, VO_MEM_INFO *info)
{
	if (!info)
		return VO_ERR_INVALID_ARG;
	info->VBuffer = malloc(info->Size);
	return info->VBuffer ? VO_ERR_NONE : VO_ERR_OUTOF_MEMORY;
}
static VO_U32 memFree(VO_S32, VO_PTR p) { free(p); return VO_ERR_NONE; }
static VO_U32 memSet(VO_S32, VO_PTR p, VO_U8 v, VO_U32 n) { memset(p, v, n); return VO_ERR_NONE; }
static VO_U32 memCopy(VO_S32, VO_PTR d, VO_PTR s, VO_U32 n) { memcpy(d, s, n); return VO_ERR_NONE; }
static VO_U32 memCheck(VO_S32, VO_PTR, VO_U32) { return VO_ERR_NONE; }
static VO_S32 memCompare(VO_S32, VO_PTR a, VO_PTR b, VO_U32 n) { return memcmp(a, b, n); }
static VO_U32 memMove(VO_S32, VO_PTR d, VO_PTR s, VO_U32 n) { memmove(d, s, n); return VO_ERR_NONE; }

static VO_MEM_OPERATOR g_memOps = {
	memAlloc, memFree, memSet, memCopy, memCheck, memCompare, memMove,
};

/*
 * Both stock decoders carry the VisualOn evaluation check (voCheckLib*):
 * without a check module, voCheckLibCheckAudio clears every output frame
 * after the first 1000, so the sound stops about 43 s after each Init.
 *
 * With a library operator in reserved1 (and memflag & 0xF0 set), the check
 * loads its module through that operator instead of dlopen and keeps quiet
 * once the module's Init passed the handshake: Init gets a buffer whose
 * pointer is offset by CHECK_BUF_OFFSET, holding four 1024-byte blocks at
 * [0..3] and scrambled copies at [4..7] that it has to restore. Every other
 * entry (voCheckDllCheckAudio and the video ones) is a no-op here.
 */
#define VO_IMF_LIBOP		0x10
#define CHECK_BUF_OFFSET	0x131ccdc
#define CHECK_BLOCK		1024

struct VoLibOp {
	VO_PTR userData;
	VO_PTR (*loadLib)(VO_PTR user, const char *name, VO_S32 flag);
	VO_PTR (*getAddress)(VO_PTR user, VO_PTR lib, const char *name, VO_S32 flag);
	VO_S32 (*freeLib)(VO_PTR user, VO_PTR lib, VO_S32 flag);
};

static int g_checkLib, g_checkHandle;

static VO_U32 checkInit(VO_PTR *handle, VO_U32, VO_U32, VO_PTR buf)
{
	uint8_t **blocks = (uint8_t **)((uint8_t *)buf - CHECK_BUF_OFFSET);
	for (int i = 0; i < 4; i++)
		memcpy(blocks[4 + i], blocks[i], CHECK_BLOCK);
	*handle = &g_checkHandle;
	return VO_ERR_NONE;
}
static VO_U32 checkNop() { return VO_ERR_NONE; }

static VO_PTR libLoad(VO_PTR, const char *, VO_S32) { return &g_checkLib; }
static VO_PTR libGetAddress(VO_PTR, VO_PTR, const char *name, VO_S32)
{
	return strcmp(name, "voCheckDllInit") ? (VO_PTR)checkNop : (VO_PTR)checkInit;
}
static VO_S32 libFree(VO_PTR, VO_PTR, VO_S32) { return VO_ERR_NONE; }

static VoLibOp g_libOps = { nullptr, libLoad, libGetAddress, libFree };

/*
 * The app ships the blobs as jni_libs, so a bare name resolves in the app's
 * classloader namespace. tdmbtest falls back to the places they may be found.
 */
static void *loadLib(const char *name)
{
	void *h = dlopen(name, RTLD_NOW);
	if (h)
		return h;
	LOGW("dlopen %s: %s", name, dlerror());
	std::vector<std::string> dirs;
	if (const char *env = getenv("TDMB_VO_DIR"))
		dirs.push_back(env);
	dirs.push_back("/data/local/tmp");
	dirs.push_back("/system/app/Dmb/lib/arm");
	dirs.push_back("/system/app/Dmb/Dmb.apk!/lib/armeabi-v7a");
	dirs.push_back("/system/lib");
	dirs.push_back("/vendor/lib");
	for (auto &d : dirs) {
		std::string path = d + "/" + name;
		h = dlopen(path.c_str(), RTLD_NOW);
		if (h) {
			LOGI("loaded %s", path.c_str());
			return h;
		}
	}
	LOGE("cannot load %s: %s", name, dlerror());
	return nullptr;
}

typedef VO_S32 (*GetApiFn)(VO_AUDIO_CODECAPI *);

/* Loaded once, never unloaded: the blobs keep global state (g_hAACDecInst...). */
static bool getApi(VoDecoder::Codec c, VO_AUDIO_CODECAPI *api)
{
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static void *libs[2];
	static bool tried[2];
	const char *lib = c == VoDecoder::AAC ? "libvoAACDec.so" : "libvoMP3Dec.so";
	const char *sym = c == VoDecoder::AAC ? "voGetAACDecAPI" : "voGetMP3DecAPI";

	pthread_mutex_lock(&lock);
	if (!libs[c] && !tried[c])	/* one attempt per process: no log flood */
		libs[c] = loadLib(lib);
	tried[c] = true;
	void *h = libs[c];
	pthread_mutex_unlock(&lock);
	if (!h)
		return false;
	GetApiFn fn = (GetApiFn)dlsym(h, sym);
	if (!fn) {
		LOGE("%s: no %s", lib, sym);
		return false;
	}
	VO_S32 r = fn(api);
	LOGI("%s() = 0x%08x", sym, (unsigned)r);
	return r == VO_ERR_NONE && api->Init && api->SetInputData && api->GetOutputData &&
	       api->SetParam && api->Uninit;
}

bool VoDecoder::open(Codec c)
{
	close();
	codec_ = c;
	if (!getApi(c, &api_))
		return false;
	VO_CODEC_INIT_USERDATA ud = {};
	ud.memflag = (VO_INIT_MEM_FlAG)(VO_IMF_USERMEMOPERATOR | VO_IMF_LIBOP);
	ud.memData = &g_memOps;
	ud.reserved1 = (VO_U32)(uintptr_t)&g_libOps;
	/*
	 * VO_AUDIO_CODINGTYPE (voAudio.h): AAC = 8, MP3 = 12. The stock DAB
	 * wrapper (libdmb_MPEG2Codec.so) passes 11 (MP1) to its MP3 build; the
	 * stock libvoMP3Dec Init does not look at the type at all.
	 */
	VO_AUDIO_CODINGTYPE type = c == AAC ? VO_AUDIO_CodingAAC : VO_AUDIO_CodingMP3;
	VO_U32 r = api_.Init(&h_, type, &ud);
	LOGI("VO %s Init(type %d) = 0x%08x handle %p", c == AAC ? "AAC" : "MP3", (int)type,
	     (unsigned)r, h_);
	if (r != VO_ERR_NONE || !h_) {
		h_ = nullptr;
		return false;
	}
	out_.assign(16384, 0);	/* 2048 samples x 8 channels: HE-AAC worst case */
	calls_ = errors_ = 0;
	return true;
}

void VoDecoder::close()
{
	if (!h_)
		return;
	VO_U32 r = api_.Uninit(h_);
	LOGI("VO %s Uninit = 0x%08x", codec_ == AAC ? "AAC" : "MP3", (unsigned)r);
	h_ = nullptr;
}

uint32_t VoDecoder::setParam(int32_t id, void *data, const char *name)
{
	if (!h_)
		return VO_ERR_WRONG_STATUS;
	VO_U32 r = api_.SetParam(h_, id, data);
	LOGI("VO %s SetParam(%s 0x%08x) = 0x%08x", codec_ == AAC ? "AAC" : "MP3", name,
	     (unsigned)id, (unsigned)r);
	return r;
}

int VoDecoder::decode(const uint8_t *p, size_t n, PcmSink *sink, int maxFrames)
{
	if (!h_)
		return -1;
	/* the decoder may keep the pointer until it asks for more: keep our own copy */
	in_.assign(p, p + n);
	VO_CODECBUFFER in = {};
	in.Buffer = in_.data();
	in.Length = (VO_U32)in_.size();

	/*
	 * Every return code is logged: all of them for the first calls, then
	 * the unexpected ones (rate limited when they repeat).
	 */
	const char *tag = codec_ == AAC ? "AAC" : "MP3";
	calls_++;
	bool verbose = calls_ <= 40;
	VO_U32 r = api_.SetInputData(h_, &in);
	if (verbose || r != VO_ERR_NONE)
		LOGD("VO %s SetInputData(%zu) = 0x%08x", tag, n, (unsigned)r);
	if (r != VO_ERR_NONE)
		return -1;

	int frames = 0;
	bool failed = false;
	size_t used = 0;
	for (int i = 0; i < 16 && frames < maxFrames; i++) {
		VO_CODECBUFFER out = {};
		out.Buffer = (VO_PBYTE)out_.data();
		out.Length = (VO_U32)(out_.size() * sizeof(int16_t));
		VO_AUDIO_OUTPUTINFO info = {};
		r = api_.GetOutputData(h_, &out, &info);
		if (r == VO_ERR_INPUT_BUFFER_SMALL) {
			if (verbose)
				LOGD("VO %s GetOutputData = 0x%08x (needs input)", tag, (unsigned)r);
			break;
		}
		if (r != VO_ERR_NONE) {
			errors_++;
			if (verbose || errors_ <= 100 || errors_ % 500 == 0)
				LOGW("VO %s GetOutputData = 0x%08x (error %u)", tag, (unsigned)r, errors_);
			failed = true;
			break;
		}
		if (verbose)
			LOGD("VO %s GetOutputData = 0 len %u rate %d ch %d bits %d used %u", tag,
			     (unsigned)out.Length, (int)info.Format.SampleRate, (int)info.Format.Channels,
			     (int)info.Format.SampleBits, (unsigned)info.InputUsed);
		if (out.Length == 0)
			continue;
		if (out.Length > out_.size() * sizeof(int16_t) || info.Format.SampleRate <= 0 ||
		    info.Format.Channels <= 0) {
			failed = true;
			break;
		}
		sink->pcm(out_.data(), out.Length, info.Format.SampleRate, info.Format.Channels);
		frames++;
		/* several frames in one input (ADTS, MP2): stop once it is all used */
		used += info.InputUsed;
		if (info.InputUsed == 0 || used >= n)
			break;
	}
	return failed && !frames ? -1 : frames;
}

static const int kSampleRates[13] = {
	96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350,
};

bool parseAsc(const uint8_t *p, size_t n, Asc *a)
{
	BitReader br(p, n);
	*a = Asc();
	auto aot = [&br]() { int t = br.get(5); return t == 31 ? 32 + (int)br.get(6) : t; };
	auto rate = [&br](int *sfi) {
		*sfi = br.get(4);
		return *sfi == 15 ? (int)br.get(24) : (*sfi < 13 ? kSampleRates[*sfi] : 0);
	};
	a->aot = aot();
	a->sampleRate = rate(&a->sfi);
	a->channels = br.get(4);
	if (a->aot == 5 || a->aot == 29) {
		/* 1.6.2.1: explicit hierarchical SBR (/PS) signalling: core AOT follows */
		int extSfi;
		a->extAot = a->aot;
		a->extSampleRate = rate(&extSfi);
		a->aot = aot();
	}
	return !br.err && a->aot > 0 && a->sampleRate > 0;
}

bool makeAdtsHeader(const Asc &a, size_t payload, uint8_t h[7])
{
	if (a.aot < 1 || a.aot > 4 || a.channels < 1 || a.channels > 7)
		return false;
	int sfi = a.sfi;
	if (sfi >= 13) {
		sfi = -1;
		for (int i = 0; i < 13; i++)
			if (kSampleRates[i] == a.sampleRate)
				sfi = i;
		if (sfi < 0)
			return false;
	}
	size_t len = payload + 7;
	if (len > 0x1FFF)
		return false;
	int profile = a.aot - 1;
	/* syncword(12) ID(1)=0 MPEG-4 layer(2)=0 protection_absent(1)=1 */
	h[0] = 0xFF;
	h[1] = 0xF1;
	/* profile(2) sfi(4) private(1) channel_configuration(3)... */
	h[2] = (uint8_t)(profile << 6 | sfi << 2 | (a.channels >> 2));
	/* ...original/copy(1) home(1) copyright id bit/start(2) frame_length(13)... */
	h[3] = (uint8_t)((a.channels & 3) << 6 | (len >> 11));
	h[4] = (uint8_t)(len >> 3);
	/* ...buffer_fullness(11)=0x7FF (VBR) number_of_raw_data_blocks(2)=0 */
	h[5] = (uint8_t)((len & 7) << 5 | 0x1F);
	h[6] = 0xFC;
	return true;
}

bool parseMpaHeader(const uint8_t *p, MpaHeader *h)
{
	static const uint16_t kBr[5][15] = {
		{0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},	/* V1 L1 */
		{0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},	/* V1 L2 */
		{0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},	/* V1 L3 */
		{0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},	/* V2 L1 */
		{0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},		/* V2 L2/L3 */
	};
	static const int kSr[3] = {44100, 48000, 32000};

	if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0)
		return false;
	int ver = (p[1] >> 3) & 3, layer = (p[1] >> 1) & 3;
	int brIdx = p[2] >> 4, srIdx = (p[2] >> 2) & 3, pad = (p[2] >> 1) & 1;
	if (ver == 1 || layer == 0 || brIdx == 0 || brIdx == 15 || srIdx == 3)
		return false;	/* reserved, or free format which we cannot frame */
	h->version = ver == 3 ? 1 : ver == 2 ? 2 : 25;
	h->layer = 4 - layer;
	int tab = h->version == 1 ? h->layer - 1 : (h->layer == 1 ? 3 : 4);
	h->bitrate = kBr[tab][brIdx];
	h->sampleRate = kSr[srIdx] >> (h->version == 1 ? 0 : h->version == 2 ? 1 : 2);
	h->channels = (p[3] >> 6) == 3 ? 1 : 2;
	int br = h->bitrate * 1000;
	if (h->layer == 1) {
		h->samples = 384;
		h->frameLen = (12 * br / h->sampleRate + pad) * 4;
	} else if (h->layer == 2 || h->version == 1) {
		h->samples = 1152;
		h->frameLen = 144 * br / h->sampleRate + pad;
	} else {
		h->samples = 576;
		h->frameLen = 72 * br / h->sampleRate + pad;
	}
	return h->frameLen > 4;
}

} // namespace tdmb
