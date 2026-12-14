/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.dmb;

import org.json.JSONException;
import org.json.JSONObject;

import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.util.Locale;

/** One scanned service: a TV (DMB) or radio (DAB) channel. */
public final class Channel {
    public static final int TYPE_RADIO = 1;
    public static final int TYPE_TV = 2;
    public static final int TYPE_DATA = 3;

    /** The Korean T-DMB blocks 7A..13C. */
    public static final int[] FREQUENCIES_KHZ = {
        175280, 177008, 178736,
        181280, 183008, 184736,
        187280, 189008, 190736,
        193280, 195008, 196736,
        199280, 201008, 202736,
        205280, 207008, 208736,
        211280, 213008, 214736,
    };

    public final int freqKhz;
    public final int eid;
    public final String ensemble;
    public final int sid;
    public final String label;
    public final int type;
    public final int subchId;
    public final int bitrateKbps;

    public Channel(int freqKhz, int eid, String ensemble, int sid, String label, int type,
            int subchId, int bitrateKbps) {
        this.freqKhz = freqKhz;
        this.eid = eid;
        this.ensemble = ensemble;
        this.sid = sid;
        this.label = label;
        this.type = type;
        this.subchId = subchId;
        this.bitrateKbps = bitrateKbps;
    }

    public boolean isTv() {
        return type == TYPE_TV;
    }

    /** A stable key for the last played channel. */
    public String key() {
        return freqKhz + ":" + sid + ":" + subchId;
    }

    /** The block name of a frequency, 7A..13C. */
    public static String blockName(int freqKhz) {
        for (int i = 0; i < FREQUENCIES_KHZ.length; i++) {
            if (FREQUENCIES_KHZ[i] == freqKhz) {
                return (7 + i / 3) + String.valueOf((char) ('A' + i % 3));
            }
        }
        return "";
    }

    /** "7A · 175.280 MHz" */
    public static String describeFrequency(int freqKhz) {
        String block = blockName(freqKhz);
        String mhz = String.format(Locale.US, "%d.%03d MHz", freqKhz / 1000, freqKhz % 1000);
        return block.isEmpty() ? mhz : block + " · " + mhz;
    }

    /**
     * Decodes an FIC label. The Korean broadcasters send EUC-KR whatever the
     * charset field says: any byte from 0x80 up means EUC-KR, else it is
     * ISO-8859-1 (the EBU Latin set agrees with it for ASCII).
     */
    public static String decodeLabel(byte[] raw) {
        if (raw == null) {
            return "";
        }
        int len = raw.length;
        // The labels are padded with spaces, some with NULs
        while (len > 0 && (raw[len - 1] == 0 || raw[len - 1] == ' ')) {
            len--;
        }
        boolean high = false;
        for (int i = 0; i < len; i++) {
            if ((raw[i] & 0xff) >= 0x80) {
                high = true;
                break;
            }
        }
        Charset cs = StandardCharsets.ISO_8859_1;
        if (high) {
            try {
                cs = Charset.forName("EUC-KR");
            } catch (RuntimeException e) {
                cs = StandardCharsets.ISO_8859_1;
            }
        }
        return new String(raw, 0, len, cs).replace('\u0000', ' ').trim();
    }

    JSONObject toJson() throws JSONException {
        JSONObject o = new JSONObject();
        o.put("freq", freqKhz);
        o.put("eid", eid);
        o.put("ensemble", ensemble);
        o.put("sid", sid);
        o.put("label", label);
        o.put("type", type);
        o.put("subch", subchId);
        o.put("bitrate", bitrateKbps);
        return o;
    }

    static Channel fromJson(JSONObject o) throws JSONException {
        return new Channel(o.getInt("freq"), o.optInt("eid"), o.optString("ensemble"),
                o.getInt("sid"), o.optString("label"), o.getInt("type"), o.getInt("subch"),
                o.optInt("bitrate"));
    }
}
