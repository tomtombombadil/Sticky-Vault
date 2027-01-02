package io.github.tomtombombadil.stickyvault;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.view.View;
import android.view.animation.LinearInterpolator;

/**
 * A bank vault door (Tom, 2027-01-01). Where it is: 0 wide open, SHUT closed, 1 wheel turned and
 * bolts out. It runs to where it should be from wherever it is, so it can turn round halfway.
 * The app icon is the same door: tools/make_icon.py.
 */
final class VaultView extends View {
    static final float SHUT = 0.5f;
    private static final int DARK = 0xFF14181C, STEEL = 0xFFCED4DA, EDGE = 0xFF707880, FRAME = 0xFF5C646C;
    private static final int BOLT = 0xFFA8B0B8, SHINE = 0xFFE8ECF0;
    private static final int BOLTS = 12, SPOKES = 4;
    private static final float R = 21, THICK = 13;
    private static final long WHOLE = 1900;  // ms, from open to bolted

    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final Runnable moved;
    private ValueAnimator run;
    private float at, target;

    VaultView(Context c, Runnable moved) {
        super(c);
        this.moved = moved;
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
    }

    float at() {
        return at;
    }

    void go(float to, boolean slowly) {
        if (slowly && to == target) return;  // there, or on its way
        target = to;
        if (run != null) run.cancel();
        run = null;
        if (!slowly || !ValueAnimator.areAnimatorsEnabled()) {
            at = to;
            invalidate();
            return;
        }
        run = ValueAnimator.ofFloat(at, to);
        run.setDuration(Math.max(1, (long) (WHOLE * Math.abs(to - at))));
        run.setInterpolator(new LinearInterpolator());
        run.addUpdateListener(a -> {
            at = (float) a.getAnimatedValue();
            invalidate();
            moved.run();
        });
        run.start();
    }

    @Override
    protected void onDetachedFromWindow() {
        super.onDetachedFromWindow();
        if (run != null) run.cancel();
        run = null;
        at = target;
    }

    /** 0 to 1 while `at` goes from one to the other, gently at both ends. */
    static float part(float at, float from, float to) {
        final float t = Math.max(0, Math.min(1, (at - from) / (to - from)));
        return t * t * (3 - 2 * t);
    }

    @Override
    protected void onDraw(Canvas g) {
        final float open = 1 - part(at, 0, SHUT), out = part(at, 0.62f, 0.9f), turn = 360 * part(at, SHUT, 0.95f);
        final double angle = Math.toRadians(50 * open);
        final float c = (float) Math.cos(angle), s = (float) Math.sin(angle);
        final float hole = 9 * open, front = -13.5f * open, back = front + THICK * s, middle = front + THICK * s * 0.55f;
        g.save();
        g.translate(getWidth() / 2f, getHeight() / 2f);
        final float unit = Math.min(getWidth() / 68f, getHeight() / 60f);
        g.scale(unit, unit);
        g.translate(-5 * open, 0);

        disc(g, hole, 29.5f, 1, DARK);
        disc(g, hole, 28, 1, FRAME);
        disc(g, hole, 22.6f, 1, DARK);
        final boolean shut = open < 0.02f;
        if (shut && out > 0.02f) for (int i = 0; i < BOLTS; i++) bolt(g, i, out);
        slab(g, front, back, R + 1.2f, c, DARK);
        slab(g, front, back, R, c, EDGE);
        if (!shut) for (int i = 0; i < BOLTS; i++) end(g, i, middle, c, s);
        disc(g, front, R + 1.2f, c, DARK);
        disc(g, front, R, c, STEEL);
        disc(g, front, R - 3.2f, c, DARK);
        disc(g, front, R - 4.5f, c, STEEL);

        disc(g, front, 11.5f, c, DARK);
        disc(g, front, 8.3f, c, STEEL);
        for (int i = 0; i < SPOKES; i++) {
            final double t = Math.toRadians(turn + 360f / SPOKES * i);
            line(g, front, 0, front + 10 * (float) Math.cos(t) * c, 10 * (float) Math.sin(t), 3, DARK);
        }
        disc(g, front, 4, c, DARK);
        disc(g, front, 1.5f, c, STEEL);
        g.restore();
    }

    /** A circle on the door, seen from the side by as much as the door is turned. */
    private void disc(Canvas g, float x, float r, float narrow, int color) {
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(color);
        g.drawOval(x - r * narrow, -r, x + r * narrow, r, paint);
    }

    private void slab(Canvas g, float front, float back, float r, float narrow, int color) {
        disc(g, back, r, narrow, color);
        g.drawRect(front, -r, back, r, paint);
    }

    private void line(Canvas g, float x, float y, float x2, float y2, float wide, int color) {
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(wide);
        paint.setColor(color);
        g.drawLine(x, y, x2, y2, paint);
    }

    private static double around(int i) {
        return Math.toRadians(360.0 / BOLTS * (i + 0.5));
    }

    /** A round steel bar, pushed out of the closed door into the frame. */
    private void bolt(Canvas g, int i, float out) {
        final float u = (float) Math.cos(around(i)), v = (float) Math.sin(around(i)), from = R - 0.5f, to = R + 0.3f + 5.6f * out;
        paint.setStrokeCap(Paint.Cap.ROUND);
        line(g, from * u, from * v, to * u, to * v, 4.6f, DARK);
        line(g, from * u, from * v, to * u, to * v, 3.3f, BOLT);
        line(g, from * u, from * v - 0.6f, to * u, to * v - 0.6f, 1.1f, SHINE);
        paint.setStrokeCap(Paint.Cap.BUTT);
    }

    /** The end of a bolt that is pulled in: a round spot on the door's curved edge. */
    private void end(Canvas g, int i, float middle, float c, float s) {
        final float u = (float) Math.cos(around(i)), v = (float) Math.sin(around(i));
        if (u < 0.1f) return;  // on the far side
        paint.setStyle(Paint.Style.FILL);
        for (int k = 0; k < 2; k++) {
            final float q = k == 0 ? 2.5f : 1.7f;
            path.rewind();
            for (int j = 0; j < 24; j++) {
                final float a = q * (float) Math.cos(Math.PI * j / 12), b = q * (float) Math.sin(Math.PI * j / 12);
                final float x = middle + R * u * c - b * v * c + a * s, y = R * v + b * u;
                if (j == 0) path.moveTo(x, y);
                else path.lineTo(x, y);
            }
            path.close();
            paint.setColor(k == 0 ? DARK : 0xFFBEC5CC);
            g.drawPath(path, paint);
        }
    }
}
