/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * JNI for org.lineageos.dmb.TdmbNative (see dmb-design.md for the contract).
 */
#include <jni.h>
#include <pthread.h>
#include <string.h>

#include <vector>

#include "common.h"
#include "fic.h"
#include "player.h"
#include "tuner.h"

using namespace tdmb;

#define CLS "org/lineageos/dmb/TdmbNative"

static JavaVM *g_vm;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static Tuner g_tuner;
static Player g_player;

static struct {
	jclass ensemble, service;
	jmethodID ensembleInit, serviceInit;
	jfieldID eFreq, eEid, eLabel, eServices;
	jfieldID sSid, sLabel, sType, sSubch, sBitrate;
	jmethodID onVideoFormat, onVideoFrame, onAudioFormat, onAudioPcm, onError;
} J;

struct Locker {
	Locker() { pthread_mutex_lock(&g_lock); }
	~Locker() { pthread_mutex_unlock(&g_lock); }
};

/* Calls the Java Listener from the playback thread. */
class JniSink : public Sink {
public:
	JniSink(JNIEnv *env, jobject listener) { listener_ = env->NewGlobalRef(listener); }
	~JniSink() override
	{
		JNIEnv *env;
		if (g_vm->GetEnv((void **)&env, JNI_VERSION_1_6) == JNI_OK) {
			env->DeleteGlobalRef(listener_);
		} else if (g_vm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
			env->DeleteGlobalRef(listener_);
			g_vm->DetachCurrentThread();
		}
	}
	void threadStart() override
	{
		JavaVMAttachArgs args = {JNI_VERSION_1_6, "tdmb-play", nullptr};
		if (g_vm->AttachCurrentThread(&env_, &args) != JNI_OK) {
			LOGE("AttachCurrentThread failed");
			env_ = nullptr;
		}
	}
	void threadStop() override
	{
		if (env_)
			g_vm->DetachCurrentThread();
		env_ = nullptr;
	}
	void videoFormat(bool hevc, int w, int h, const Bytes &csd0, const Bytes &csd1) override
	{
		if (!env_)
			return;
		jstring mime = env_->NewStringUTF(hevc ? "video/hevc" : "video/avc");
		jbyteArray a = array(csd0.data(), csd0.size());
		jbyteArray b = csd1.empty() ? nullptr : array(csd1.data(), csd1.size());
		if (mime && a && (b || csd1.empty()))
			env_->CallVoidMethod(listener_, J.onVideoFormat, mime, w, h, a, b);
		if (mime)
			env_->DeleteLocalRef(mime);
		done(a, b);
	}
	void videoFrame(const uint8_t *p, size_t n, int64_t pts, bool key) override
	{
		if (!env_)
			return;
		jbyteArray a = array(p, n);
		if (a)
			env_->CallVoidMethod(listener_, J.onVideoFrame, a, (jint)n, (jlong)pts,
					     (jboolean)key);
		done(a);
	}
	void audioFormat(int rate, int ch) override
	{
		if (!env_)
			return;
		env_->CallVoidMethod(listener_, J.onAudioFormat, rate, ch);
		done();
	}
	void audioPcm(const uint8_t *p, size_t n, int64_t pts) override
	{
		if (!env_)
			return;
		jbyteArray a = array(p, n);
		if (a)
			env_->CallVoidMethod(listener_, J.onAudioPcm, a, (jint)n, (jlong)pts);
		done(a);
	}
	void error(int code, const char *msg) override
	{
		LOGW("error %d: %s", code, msg);
		if (!env_)
			return;
		jstring s = env_->NewStringUTF(msg);
		if (s)
			env_->CallVoidMethod(listener_, J.onError, code, s);
		done(s);
	}

private:
	/* a new array per callback: Java may keep it (queues), so no sharing */
	jbyteArray array(const uint8_t *p, size_t n)
	{
		jbyteArray a = env_->NewByteArray((jsize)n);
		if (a)
			env_->SetByteArrayRegion(a, 0, (jsize)n, (const jbyte *)p);
		return a;
	}
	void done(jobject a = nullptr, jobject b = nullptr)
	{
		if (env_->ExceptionCheck()) {
			LOGE("exception in a Listener callback");
			env_->ExceptionDescribe();
			env_->ExceptionClear();
		}
		if (a)
			env_->DeleteLocalRef(a);
		if (b)
			env_->DeleteLocalRef(b);
	}

	jobject listener_;
	JNIEnv *env_ = nullptr;
};

static jboolean nOpen(JNIEnv *, jclass)
{
	Locker l;
	return g_tuner.open();
}

static void nClose(JNIEnv *, jclass)
{
	Locker l;
	g_player.stop();
	g_tuner.close();
}

static jbyteArray labelArray(JNIEnv *env, const uint8_t *label, bool has)
{
	jbyteArray a = env->NewByteArray(has ? 16 : 0);
	if (a && has)
		env->SetByteArrayRegion(a, 0, 16, (const jbyte *)label);
	return a;
}

static jobject nScan(JNIEnv *env, jclass, jint freqKhz, jint timeoutMs)
{
	Locker l;
	if (!g_tuner.isOpen())
		return nullptr;
	g_player.stop();

	FicParser fic;
	if (!scanEnsemble(g_tuner, freqKhz, timeoutMs, &fic))
		return nullptr;

	std::vector<const FicService *> list;
	for (auto &s : fic.services)
		if (s.type())
			list.push_back(&s);
	if (list.empty())
		return nullptr;

	jobjectArray arr = env->NewObjectArray((jsize)list.size(), J.service, nullptr);
	if (!arr)
		return nullptr;
	for (size_t i = 0; i < list.size(); i++) {
		const FicService &s = *list[i];
		jobject o = env->NewObject(J.service, J.serviceInit);
		if (!o)
			return nullptr;
		jbyteArray lab = labelArray(env, s.label, s.hasLabel);
		env->SetIntField(o, J.sSid, (jint)s.sid);
		env->SetObjectField(o, J.sLabel, lab);
		env->SetIntField(o, J.sType, s.type());
		env->SetIntField(o, J.sSubch, s.subchId);
		env->SetIntField(o, J.sBitrate, fic.subch[s.subchId].bitrate);
		env->SetObjectArrayElement(arr, (jsize)i, o);
		env->DeleteLocalRef(lab);
		env->DeleteLocalRef(o);
		LOGI("  SId 0x%04x type %d subch %d %d kbit/s TMId %d ty %d", s.sid, s.type(),
		     s.subchId, fic.subch[s.subchId].bitrate, s.tmid, s.ty);
	}
	jobject e = env->NewObject(J.ensemble, J.ensembleInit);
	if (!e)
		return nullptr;
	jbyteArray lab = labelArray(env, fic.label, fic.haveLabel);
	env->SetIntField(e, J.eFreq, freqKhz);
	env->SetIntField(e, J.eEid, fic.eid);
	env->SetObjectField(e, J.eLabel, lab);
	env->SetObjectField(e, J.eServices, arr);
	env->DeleteLocalRef(lab);
	env->DeleteLocalRef(arr);
	return e;
}

static jboolean nStart(JNIEnv *env, jclass, jint freqKhz, jint subchId, jint type, jint bitrate,
		       jobject listener)
{
	Locker l;
	if (!listener || !g_tuner.isOpen())
		return false;
	return g_player.startTuner(&g_tuner, freqKhz, subchId, type, bitrate,
				   new JniSink(env, listener));
}

static jboolean nStartFile(JNIEnv *env, jclass, jstring path, jint type, jobject listener)
{
	Locker l;
	if (!listener || !path || (type != TYPE_DAB && type != TYPE_DMB))
		return false;
	const char *p = env->GetStringUTFChars(path, nullptr);
	if (!p)
		return false;
	bool ok = g_player.startFile(p, type, new JniSink(env, listener));
	env->ReleaseStringUTFChars(path, p);
	return ok;
}

static void nStop(JNIEnv *, jclass)
{
	Locker l;
	g_player.stop();
}

static jintArray nSignal(JNIEnv *env, jclass)
{
	struct fc8080_signal s;
	{
		Locker l;
		if (!g_tuner.signal(&s))
			return nullptr;
	}
	jint v[6] = {(jint)s.locked, (jint)s.pcber, (jint)s.rsber, s.rssi, (jint)s.level,
		     (jint)s.dropped};
	jintArray a = env->NewIntArray(6);
	if (a)
		env->SetIntArrayRegion(a, 0, 6, v);
	return a;
}

static void nSetCasDir(JNIEnv *env, jclass, jstring dir)
{
	const char *d = env->GetStringUTFChars(dir, nullptr);
	if (d) {
		TsCas::setStorage(d);
		env->ReleaseStringUTFChars(dir, d);
	}
}

static const JNINativeMethod kMethods[] = {
	{"open", "()Z", (void *)nOpen},
	{"close", "()V", (void *)nClose},
	{"scan", "(II)L" CLS "$Ensemble;", (void *)nScan},
	{"start", "(IIIIL" CLS "$Listener;)Z", (void *)nStart},
	{"startFile", "(Ljava/lang/String;IL" CLS "$Listener;)Z", (void *)nStartFile},
	{"stop", "()V", (void *)nStop},
	{"signal", "()[I", (void *)nSignal},
	{"setCasDir", "(Ljava/lang/String;)V", (void *)nSetCasDir},
};

static jclass globalClass(JNIEnv *env, const char *name)
{
	jclass c = env->FindClass(name);
	if (!c) {
		LOGE("class %s not found", name);
		return nullptr;
	}
	jclass g = (jclass)env->NewGlobalRef(c);
	env->DeleteLocalRef(c);
	return g;
}

jint JNI_OnLoad(JavaVM *vm, void *)
{
	JNIEnv *env;
	g_vm = vm;
	if (vm->GetEnv((void **)&env, JNI_VERSION_1_6) != JNI_OK)
		return JNI_ERR;

	jclass cls = env->FindClass(CLS);
	J.ensemble = globalClass(env, CLS "$Ensemble");
	J.service = globalClass(env, CLS "$Service");
	jclass listener = env->FindClass(CLS "$Listener");
	if (!cls || !J.ensemble || !J.service || !listener) {
		env->ExceptionClear();
		LOGE("TdmbNative classes missing");
		return JNI_ERR;
	}
	J.ensembleInit = env->GetMethodID(J.ensemble, "<init>", "()V");
	J.serviceInit = env->GetMethodID(J.service, "<init>", "()V");
	J.eFreq = env->GetFieldID(J.ensemble, "freqKhz", "I");
	J.eEid = env->GetFieldID(J.ensemble, "eid", "I");
	J.eLabel = env->GetFieldID(J.ensemble, "label", "[B");
	J.eServices = env->GetFieldID(J.ensemble, "services", "[L" CLS "$Service;");
	J.sSid = env->GetFieldID(J.service, "sid", "I");
	J.sLabel = env->GetFieldID(J.service, "label", "[B");
	J.sType = env->GetFieldID(J.service, "type", "I");
	J.sSubch = env->GetFieldID(J.service, "subchId", "I");
	J.sBitrate = env->GetFieldID(J.service, "bitrateKbps", "I");
	J.onVideoFormat = env->GetMethodID(listener, "onVideoFormat", "(Ljava/lang/String;II[B[B)V");
	J.onVideoFrame = env->GetMethodID(listener, "onVideoFrame", "([BIJZ)V");
	J.onAudioFormat = env->GetMethodID(listener, "onAudioFormat", "(II)V");
	J.onAudioPcm = env->GetMethodID(listener, "onAudioPcm", "([BIJ)V");
	J.onError = env->GetMethodID(listener, "onError", "(ILjava/lang/String;)V");
	if (env->ExceptionCheck() || !J.ensembleInit || !J.serviceInit || !J.eFreq || !J.eEid ||
	    !J.eLabel || !J.eServices || !J.sSid || !J.sLabel || !J.sType || !J.sSubch ||
	    !J.sBitrate || !J.onVideoFormat || !J.onVideoFrame || !J.onAudioFormat ||
	    !J.onAudioPcm || !J.onError) {
		env->ExceptionClear();
		LOGE("TdmbNative fields or Listener methods missing");
		return JNI_ERR;
	}
	env->DeleteLocalRef(listener);

	/* one by one, so that one missing method does not lose the others */
	for (auto &m : kMethods) {
		if (env->RegisterNatives(cls, &m, 1) != JNI_OK) {
			env->ExceptionClear();
			LOGE("RegisterNatives %s%s failed", m.name, m.signature);
		}
	}
	env->DeleteLocalRef(cls);
	return JNI_VERSION_1_6;
}
