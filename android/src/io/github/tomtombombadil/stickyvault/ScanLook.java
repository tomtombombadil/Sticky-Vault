package io.github.tomtombombadil.stickyvault;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/** What lies over the camera's picture: a frame to aim with, what to do, and Cancel. */
final class ScanLook extends FrameLayout {
    private final TextView text;

    /** Dark around a clear square with white corners. */
    private static final class Frame extends View {
        private final Paint dark = new Paint(Paint.ANTI_ALIAS_FLAG), white = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path around = new Path(), corners = new Path();

        Frame(Context c) {
            super(c);
            dark.setColor(0x99000000);
            white.setColor(Ui.WHITE);
            white.setStyle(Paint.Style.STROKE);
            white.setStrokeWidth(Ui.dp(c, 5));
            white.setStrokeCap(Paint.Cap.ROUND);
        }

        @Override
        protected void onSizeChanged(int w, int h, int oldW, int oldH) {
            final float side = Math.min(w, h) * 0.72f, x = (w - side) / 2, y = (h - side) / 2, r = Ui.dp(getContext(), 28), arm = r * 1.9f;
            around.reset();
            around.setFillType(Path.FillType.EVEN_ODD);
            around.addRect(0, 0, w, h, Path.Direction.CW);
            around.addRoundRect(new RectF(x, y, x + side, y + side), r, r, Path.Direction.CW);
            corners.reset();
            for (int i = 0; i < 4; i++) {
                final float cx = i % 2 == 0 ? x : x + side, cy = i < 2 ? y : y + side;
                final float dx = i % 2 == 0 ? 1 : -1, dy = i < 2 ? 1 : -1;
                corners.moveTo(cx, cy + dy * arm);
                corners.lineTo(cx, cy + dy * r);
                corners.quadTo(cx, cy, cx + dx * r, cy);
                corners.lineTo(cx + dx * arm, cy);
            }
        }

        @Override
        protected void onDraw(Canvas canvas) {
            canvas.drawPath(around, dark);
            canvas.drawPath(corners, white);
        }
    }

    ScanLook(Context c, OnClickListener cancel) {
        super(c);
        addView(new Frame(c), new LayoutParams(Ui.FILL, Ui.FILL));
        final FrameLayout inside = new FrameLayout(c);
        final LinearLayout top = Ui.column(c);
        final TextView title = Ui.text(c, "Scan the 2FA QR code", 26, Ui.WHITE, true);
        title.setGravity(Gravity.CENTER);
        top.addView(title, new LinearLayout.LayoutParams(Ui.FILL, Ui.WRAP));
        text = Ui.text(c, "Point the camera at the code on the website", 17, Ui.WHITE, false);
        text.setGravity(Gravity.CENTER);
        text.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        top.addView(text, Ui.at(c, Ui.FILL, Ui.WRAP, 0, 8));
        inside.addView(top, new LayoutParams(Ui.FILL, Ui.WRAP, Gravity.TOP));
        inside.addView(Ui.button(c, "Cancel", Ui.WHITE, 0xFF14181C, cancel), new LayoutParams(Ui.FILL, Ui.WRAP, Gravity.BOTTOM));
        Ui.inset(inside, Ui.dp(c, 24));
        addView(inside, new LayoutParams(Ui.FILL, Ui.FILL));
    }

    void say(String what) {
        text.setText(what);
    }

    /** How it ended: the whole page green or red. again: null = no second try. */
    static View result(Context c, boolean added, String what, OnClickListener done, OnClickListener again) {
        final int color = c.getColor(added ? R.color.good : R.color.bad);
        final LinearLayout page = Ui.column(c);
        page.setBackgroundColor(color);
        final LinearLayout middle = Ui.column(c);
        middle.setGravity(Gravity.CENTER);
        final android.widget.ImageView mark = Ui.disc(c, added ? R.drawable.check : R.drawable.cross, Ui.WHITE, 112);
        mark.setImageTintList(android.content.res.ColorStateList.valueOf(color));
        middle.addView(mark);
        final TextView title = Ui.text(c, added ? "Code added" : "Not added", 34, Ui.WHITE, true);
        title.setGravity(Gravity.CENTER);
        middle.addView(title, Ui.at(c, Ui.FILL, Ui.WRAP, 0, 26));
        final TextView text = Ui.text(c, what, 18, Ui.WHITE, false);
        text.setGravity(Gravity.CENTER);
        middle.addView(text, Ui.at(c, Ui.FILL, Ui.WRAP, 0, 8));
        page.addView(middle, new LinearLayout.LayoutParams(Ui.FILL, 0, 1));
        if (again != null) page.addView(Ui.button(c, "Try again", Ui.WHITE, color, again), Ui.at(c, Ui.FILL, Ui.WRAP, 0, 12));
        page.addView(Ui.button(c, "Done", again == null ? Ui.WHITE : 0x33FFFFFF, again == null ? color : Ui.WHITE, done),
                Ui.at(c, Ui.FILL, Ui.WRAP, 0, 12));
        Ui.inset(page, Ui.dp(c, 24));
        return page;
    }
}
