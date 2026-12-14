/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * The CAS of the HD T-DMB services (CA_system_ID 0x4B05), done by the
 * prebuilt SmartXess client (libSmartXess.so, libSmartXessPort.so). The
 * libraries are dlopen()ed when a service turns out to be scrambled, so the
 * clear services work without them.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace tdmb {

class TsCas {
public:
	~TsCas();

	/*
	 * Where the client keeps the card (default /data/.cas, which only root
	 * can create): the app gives its own files directory. Before any start.
	 */
	static void setStorage(const char *dir);

	/* A CAT / PMT section (CRC included) each time one is received. */
	void onCat(const uint8_t *sec, size_t n);
	void onPmt(const uint8_t *sec, size_t n);
	/*
	 * One TS packet, before it is demuxed: the EMM / ECM packets go to the
	 * client and a scrambled packet is descrambled in place. False: the
	 * packet could not be descrambled and is to be dropped.
	 */
	bool packet(uint8_t *pkt);

private:
	bool init();
	bool redirectStorage();
	static int storagePath(char *buf, unsigned *len, unsigned size);
	int send(int type, const std::vector<uint8_t> &data);
	static void notify(uint16_t msg, uint8_t *data, uint16_t len);

	void *lib_ = nullptr, *port_ = nullptr;
	bool tried_ = false, inited_ = false, started_ = false;
	int lastRet_ = -1;
	unsigned failed_ = 0;
	std::vector<uint8_t> cat_, pmt_;	/* the commands sent last */
	std::vector<int> caPids_;		/* EMM and ECM PIDs */

	int (*init_)(int) = nullptr;
	int (*exit_)() = nullptr;
	int (*register_)(void (*)(uint16_t, uint8_t *, uint16_t)) = nullptr;
	int (*scard_)(int, int, uint8_t *, int) = nullptr;
	int (*command_)(int, uint8_t *, int) = nullptr;
	int (*casTs_)(uint8_t *) = nullptr;
	int (*descramble_)(uint8_t *, uint8_t *, int) = nullptr;
};

} // namespace tdmb
