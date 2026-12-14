/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.dmb;

import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ImageView;
import android.widget.TextView;

import androidx.annotation.NonNull;
import androidx.recyclerview.widget.RecyclerView;

import com.google.android.material.card.MaterialCardView;

import java.util.ArrayList;
import java.util.List;

/** The channel list: a "TV" and a "Radio" header, each followed by its channel cards. */
final class ChannelAdapter extends RecyclerView.Adapter<RecyclerView.ViewHolder> {
    private static final int VIEW_HEADER = 0;
    private static final int VIEW_CHANNEL = 1;

    interface OnChannelClickListener {
        void onChannelClick(Channel channel);
    }

    private final OnChannelClickListener mListener;
    /** Integer (a header string id) or Channel. */
    private final List<Object> mItems = new ArrayList<>();
    private String mCurrentKey;

    ChannelAdapter(OnChannelClickListener listener) {
        mListener = listener;
    }

    void setChannels(List<Channel> channels) {
        mItems.clear();
        boolean tvHeader = false;
        boolean radioHeader = false;
        for (Channel c : channels) {
            if (c.isTv() && !tvHeader) {
                mItems.add(R.string.section_tv);
                tvHeader = true;
            } else if (!c.isTv() && !radioHeader) {
                mItems.add(R.string.section_radio);
                radioHeader = true;
            }
            mItems.add(c);
        }
        notifyDataSetChanged();
    }

    void setCurrent(Channel channel) {
        mCurrentKey = channel == null ? null : channel.key();
        notifyItemRangeChanged(0, mItems.size());
    }

    @Override
    public int getItemViewType(int position) {
        return mItems.get(position) instanceof Channel ? VIEW_CHANNEL : VIEW_HEADER;
    }

    @Override
    public int getItemCount() {
        return mItems.size();
    }

    @NonNull
    @Override
    public RecyclerView.ViewHolder onCreateViewHolder(@NonNull ViewGroup parent, int viewType) {
        LayoutInflater inflater = LayoutInflater.from(parent.getContext());
        if (viewType == VIEW_HEADER) {
            return new HeaderHolder(inflater.inflate(R.layout.item_header, parent, false));
        }
        return new ChannelHolder(inflater.inflate(R.layout.item_channel, parent, false));
    }

    @Override
    public void onBindViewHolder(@NonNull RecyclerView.ViewHolder holder, int position) {
        Object item = mItems.get(position);
        if (holder instanceof HeaderHolder) {
            ((HeaderHolder) holder).title.setText((Integer) item);
            return;
        }
        Channel c = (Channel) item;
        ChannelHolder h = (ChannelHolder) holder;
        h.title.setText(c.label);
        String ensemble = c.ensemble.isEmpty() ? "" : c.ensemble + " · ";
        h.subtitle.setText(ensemble + Channel.describeFrequency(c.freqKhz));
        h.icon.setImageResource(c.isTv() ? R.drawable.ic_tv : R.drawable.ic_radio);
        boolean current = c.key().equals(mCurrentKey);
        h.card.setChecked(current);
        h.playing.setVisibility(current ? View.VISIBLE : View.GONE);
        h.card.setOnClickListener(v -> mListener.onChannelClick(c));
    }

    private static final class HeaderHolder extends RecyclerView.ViewHolder {
        final TextView title;

        HeaderHolder(View v) {
            super(v);
            title = v.findViewById(R.id.header_title);
        }
    }

    private static final class ChannelHolder extends RecyclerView.ViewHolder {
        final MaterialCardView card;
        final ImageView icon;
        final TextView title;
        final TextView subtitle;
        final View playing;

        ChannelHolder(View v) {
            super(v);
            card = (MaterialCardView) v;
            icon = v.findViewById(R.id.channel_icon);
            title = v.findViewById(R.id.channel_title);
            subtitle = v.findViewById(R.id.channel_subtitle);
            playing = v.findViewById(R.id.channel_playing);
        }
    }
}
