/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.dmb;

import android.animation.ValueAnimator;
import android.content.Context;
import android.content.res.TypedArray;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.util.AttributeSet;
import android.view.View;
import android.view.animation.LinearInterpolator;

/** What the video area shows for a radio service: rings spreading out of the middle. */
public class RadioVisualView extends View {
    private static final int RINGS = 3;

    private final Paint mPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint mCore = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final ValueAnimator mAnimator = ValueAnimator.ofFloat(0f, 1f);
    private float mPhase;
    private boolean mAnimating;

    public RadioVisualView(Context context) {
        this(context, null);
    }

    public RadioVisualView(Context context, AttributeSet attrs) {
        super(context, attrs);
        TypedArray a = context.obtainStyledAttributes(attrs, new int[] { android.R.attr.tint });
        int color = a.getColor(0, 0xffffffff);
        a.recycle();
        mPaint.setStyle(Paint.Style.STROKE);
        mPaint.setColor(color);
        mCore.setColor(color);
        mAnimator.setDuration(2400);
        mAnimator.setRepeatCount(ValueAnimator.INFINITE);
        mAnimator.setInterpolator(new LinearInterpolator());
        mAnimator.addUpdateListener(anim -> {
            mPhase = (float) anim.getAnimatedValue();
            invalidate();
        });
    }

    /** Runs the rings while the sound plays. */
    public void setAnimating(boolean animating) {
        mAnimating = animating;
        updateAnimator();
        invalidate();
    }

    @Override
    protected void onVisibilityChanged(View changedView, int visibility) {
        super.onVisibilityChanged(changedView, visibility);
        updateAnimator();
    }

    @Override
    protected void onDetachedFromWindow() {
        super.onDetachedFromWindow();
        mAnimator.cancel();
    }

    private void updateAnimator() {
        boolean run = mAnimating && isShown();
        if (run && !mAnimator.isStarted()) {
            mAnimator.start();
        } else if (!run && mAnimator.isStarted()) {
            mAnimator.cancel();
            mPhase = 0f;
        }
    }

    @Override
    protected void onDraw(Canvas canvas) {
        float cx = getWidth() / 2f;
        float cy = getHeight() / 2f;
        float max = Math.min(getWidth(), getHeight()) * 0.42f;
        float core = max * 0.22f;
        mPaint.setStrokeWidth(Math.max(2f, max * 0.035f));
        for (int i = 0; i < RINGS; i++) {
            float t = (mPhase + i / (float) RINGS) % 1f;
            float r = core + (max - core) * t;
            mPaint.setAlpha((int) (255 * (1f - t) * (mAnimating ? 0.9f : 0.3f)));
            canvas.drawCircle(cx, cy, r, mPaint);
        }
        canvas.drawCircle(cx, cy, core, mCore);
    }
}
