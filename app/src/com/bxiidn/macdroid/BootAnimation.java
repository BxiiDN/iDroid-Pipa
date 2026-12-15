// SPDX-License-Identifier: GPL-3.0-or-later

package com.bxiidn.macdroid;

import android.content.res.Resources;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;

/**
 * What the panel shows while macOS is not there yet: macDroid's picture (the app's icon,
 * res/drawable-nodpi/macdroid_logo.png) rises into view and grows to its size, then breathes
 * a little while the status shows under it.
 *
 * The picture is a function of the time alone and is drawn in its own units: it is WIDTH
 * wide, its middle at x = 0, from TOP to BOTTOM, y growing downwards (PanelView lays it
 * out by these, as it did upstream's animation).
 */
final class BootAnimation {
    /** Seconds after which the picture has come in; from then on it only idles. */
    static final float INTRO = 1.6f;
    /** The picture's width and how far it reaches above and below the origin. */
    static final float WIDTH = 232, TOP = -150, BOTTOM = 74;

    private static final float SIZE = 200;               // the icon's side, in units
    private static final float IN = 0.9f;                // seconds it takes to come in
    private static final float BREATH = 3.2f;            // seconds a breath takes, once in
    private static final float TAU = (float) (2 * Math.PI);

    private final Bitmap logo;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final RectF where = new RectF();

    BootAnimation(Resources res) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inScaled = false;
        logo = BitmapFactory.decodeResource(res, R.drawable.macdroid_logo, o);
    }

    /** Draws the picture at `t` seconds, its origin at (cx, cy), `unit` pixels to a unit. */
    void draw(Canvas c, float cx, float cy, float unit, float t) {
        if (logo == null) return;
        float in = cubicOut(Math.max(0, Math.min(1, t / IN)));
        float breath = t < INTRO ? 0 : 0.5f - 0.5f * (float) Math.cos(TAU * (t - INTRO) / BREATH);
        float size = SIZE * (0.86f + 0.14f * in) * (1 - 0.015f * breath);
        float mid = (BOTTOM - SIZE / 2) + 18 * (1 - in);  // its middle: it rises as it comes in
        c.save();
        c.translate(cx, cy);
        c.scale(unit, unit);
        where.set(-size / 2, mid - size / 2, size / 2, mid + size / 2);
        paint.setAlpha((int) (255 * in * (1 - 0.12f * breath)));
        c.drawBitmap(logo, null, where, paint);
        c.restore();
    }

    private static float cubicOut(float u) {
        float v = 1 - u;
        return 1 - v * v * v;
    }
}
