/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.dmb;

import android.content.Context;
import android.util.AttributeSet;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;

/**
 * The video area: 16:9 of its width normally, the whole space when filling
 * (fullscreen, picture-in-picture). The child with the id video_surface is
 * fitted inside with the aspect of the video; the others are laid out like
 * in a FrameLayout over the whole area.
 */
public class VideoContainer extends FrameLayout {
    private static final float FRAME_ASPECT = 16f / 9f;

    private float mVideoAspect = 4f / 3f;
    private boolean mFill;

    public VideoContainer(Context context) {
        super(context);
    }

    public VideoContainer(Context context, AttributeSet attrs) {
        super(context, attrs);
    }

    public void setVideoAspect(float aspect) {
        if (aspect > 0 && Math.abs(aspect - mVideoAspect) > 0.001f) {
            mVideoAspect = aspect;
            requestLayout();
        }
    }

    public float getVideoAspect() {
        return mVideoAspect;
    }

    /** Fill the parent instead of keeping 16:9. */
    public void setFill(boolean fill) {
        if (fill != mFill) {
            mFill = fill;
            requestLayout();
        }
    }

    @Override
    protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
        int width = MeasureSpec.getSize(widthMeasureSpec);
        int height;
        if (mFill && MeasureSpec.getMode(heightMeasureSpec) != MeasureSpec.UNSPECIFIED) {
            height = MeasureSpec.getSize(heightMeasureSpec);
        } else {
            height = Math.round(width / FRAME_ASPECT);
        }
        setMeasuredDimension(width, height);

        int vw = width;
        int vh = Math.round(width / mVideoAspect);
        if (vh > height) {
            vh = height;
            vw = Math.round(height * mVideoAspect);
        }
        int wSpec = MeasureSpec.makeMeasureSpec(width, MeasureSpec.EXACTLY);
        int hSpec = MeasureSpec.makeMeasureSpec(height, MeasureSpec.EXACTLY);
        for (int i = 0; i < getChildCount(); i++) {
            View child = getChildAt(i);
            if (child.getVisibility() == GONE) {
                continue;
            }
            if (child.getId() == R.id.video_surface) {
                child.measure(MeasureSpec.makeMeasureSpec(vw, MeasureSpec.EXACTLY),
                        MeasureSpec.makeMeasureSpec(vh, MeasureSpec.EXACTLY));
            } else {
                LayoutParams lp = (LayoutParams) child.getLayoutParams();
                child.measure(
                        getChildMeasureSpec(wSpec, lp.leftMargin + lp.rightMargin, lp.width),
                        getChildMeasureSpec(hSpec, lp.topMargin + lp.bottomMargin, lp.height));
            }
        }
    }

    @Override
    protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
        int width = right - left;
        int height = bottom - top;
        for (int i = 0; i < getChildCount(); i++) {
            View child = getChildAt(i);
            if (child.getVisibility() == GONE) {
                continue;
            }
            int cw = child.getMeasuredWidth();
            int ch = child.getMeasuredHeight();
            if (child.getId() == R.id.video_surface) {
                int l = (width - cw) / 2;
                int t = (height - ch) / 2;
                child.layout(l, t, l + cw, t + ch);
                continue;
            }
            LayoutParams lp = (LayoutParams) child.getLayoutParams();
            int gravity = lp.gravity == -1 ? Gravity.TOP | Gravity.START : lp.gravity;
            int vertical = gravity & Gravity.VERTICAL_GRAVITY_MASK;
            int horizontal = Gravity.getAbsoluteGravity(gravity, getLayoutDirection())
                    & Gravity.HORIZONTAL_GRAVITY_MASK;
            int l;
            if (horizontal == Gravity.CENTER_HORIZONTAL) {
                l = (width - cw) / 2 + lp.leftMargin - lp.rightMargin;
            } else if (horizontal == Gravity.RIGHT) {
                l = width - cw - lp.rightMargin;
            } else {
                l = lp.leftMargin;
            }
            int t;
            if (vertical == Gravity.CENTER_VERTICAL) {
                t = (height - ch) / 2 + lp.topMargin - lp.bottomMargin;
            } else if (vertical == Gravity.BOTTOM) {
                t = height - ch - lp.bottomMargin;
            } else {
                t = lp.topMargin;
            }
            child.layout(l, t, l + cw, t + ch);
        }
    }
}
