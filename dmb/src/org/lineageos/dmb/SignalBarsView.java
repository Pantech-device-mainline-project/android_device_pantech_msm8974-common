/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.dmb;

import android.content.Context;
import android.content.res.TypedArray;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.util.AttributeSet;
import android.view.View;

/** The reception level, 0..4 rising bars like the status bar ones. */
public class SignalBarsView extends View {
    private static final int BARS = 4;

    private final Paint mOn = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint mOff = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF mRect = new RectF();
    private int mLevel;

    public SignalBarsView(Context context) {
        this(context, null);
    }

    public SignalBarsView(Context context, AttributeSet attrs) {
        super(context, attrs);
        TypedArray a = context.obtainStyledAttributes(attrs, new int[] { android.R.attr.tint });
        int color = a.getColor(0, 0xffffffff);
        a.recycle();
        setColor(color);
    }

    public void setColor(int color) {
        mOn.setColor(color);
        mOff.setColor(color);
        mOff.setAlpha(0x4d);
        invalidate();
    }

    /** 0..4, or -1 for unknown (all dim). */
    public void setLevel(int level) {
        level = Math.max(-1, Math.min(BARS, level));
        if (level != mLevel) {
            mLevel = level;
            setContentDescription(level < 0 ? null
                    : getResources().getString(R.string.signal_level, level));
            invalidate();
        }
    }

    public int getLevel() {
        return mLevel;
    }

    @Override
    protected void onDraw(Canvas canvas) {
        float w = getWidth() - getPaddingLeft() - getPaddingRight();
        float h = getHeight() - getPaddingTop() - getPaddingBottom();
        float gap = w / (BARS * 3f);
        float barW = (w - gap * (BARS - 1)) / BARS;
        float r = barW / 3f;
        for (int i = 0; i < BARS; i++) {
            float barH = h * (i + 1) / BARS;
            float left = getPaddingLeft() + i * (barW + gap);
            float top = getPaddingTop() + h - barH;
            mRect.set(left, top, left + barW, getPaddingTop() + h);
            canvas.drawRoundRect(mRect, r, r, i < mLevel ? mOn : mOff);
        }
    }
}
