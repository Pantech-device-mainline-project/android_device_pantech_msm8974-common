/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.dmb;

import android.content.Context;
import android.content.SharedPreferences;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONException;

import java.util.ArrayList;
import java.util.List;

/** The scanned channel list and the last played channel, in SharedPreferences as JSON. */
public final class ChannelStore {
    private static final String TAG = "DmbChannelStore";
    private static final String PREFS = "channels";
    private static final String KEY_CHANNELS = "channels_json";
    private static final String KEY_LAST = "last_channel";

    private final SharedPreferences mPrefs;

    public ChannelStore(Context context) {
        mPrefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    public List<Channel> load() {
        List<Channel> list = new ArrayList<>();
        String json = mPrefs.getString(KEY_CHANNELS, null);
        if (json == null) {
            return list;
        }
        try {
            JSONArray array = new JSONArray(json);
            for (int i = 0; i < array.length(); i++) {
                list.add(Channel.fromJson(array.getJSONObject(i)));
            }
        } catch (JSONException e) {
            Log.w(TAG, "Bad stored channel list", e);
            list.clear();
        }
        return list;
    }

    public void save(List<Channel> channels) {
        JSONArray array = new JSONArray();
        try {
            for (Channel c : channels) {
                array.put(c.toJson());
            }
        } catch (JSONException e) {
            Log.e(TAG, "Cannot store the channel list", e);
            return;
        }
        mPrefs.edit().putString(KEY_CHANNELS, array.toString()).apply();
    }

    public String getLastChannelKey() {
        return mPrefs.getString(KEY_LAST, null);
    }

    public void setLastChannelKey(String key) {
        mPrefs.edit().putString(KEY_LAST, key).apply();
    }

    /** Turns the scan results into the list: TV first, then radio, data services left out. */
    public static List<Channel> fromEnsembles(List<TdmbNative.Ensemble> ensembles) {
        List<Channel> tv = new ArrayList<>();
        List<Channel> radio = new ArrayList<>();
        for (TdmbNative.Ensemble e : ensembles) {
            if (e == null || e.services == null) {
                continue;
            }
            String ensemble = Channel.decodeLabel(e.label);
            for (TdmbNative.Service s : e.services) {
                if (s == null) {
                    continue;
                }
                if (s.type != Channel.TYPE_TV && s.type != Channel.TYPE_RADIO) {
                    continue;
                }
                String label = Channel.decodeLabel(s.label);
                if (label.isEmpty()) {
                    label = String.format("0x%04X", s.sid);
                }
                Channel c = new Channel(e.freqKhz, e.eid, ensemble, s.sid, label, s.type,
                        s.subchId, s.bitrateKbps);
                (c.isTv() ? tv : radio).add(c);
            }
        }
        List<Channel> all = new ArrayList<>(tv);
        all.addAll(radio);
        return all;
    }
}
