package io.github.tomtombombadil.stickyvault;

import android.app.Activity;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.os.Build;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** The building blocks of the app's pages: cards, round icons, buttons. */
final class Ui {
    static final int FILL = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
    static final int WHITE = 0xFFFFFFFF;

    private Ui() {}

    static int dp(Context c, float n) {
        return Math.round(n * c.getResources().getDisplayMetrics().density);
    }

    static TextView text(Context c, String s, float size, int color, boolean bold) {
        final TextView t = new TextView(c);
        t.setText(s);
        t.setTextSize(size);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        t.setLineSpacing(0, 1.1f);
        return t;
    }

    static ImageView icon(Context c, int what, int color) {
        final ImageView i = new ImageView(c);
        i.setImageResource(what);
        i.setImageTintList(ColorStateList.valueOf(color));
        return i;
    }

    static GradientDrawable shape(Context c, int color, float radius) {
        final GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(dp(c, radius));
        return g;
    }

    /** Colour with a touch effect. */
    static void back(View v, int color, float radius) {
        final Context c = v.getContext();
        v.setBackground(new RippleDrawable(ColorStateList.valueOf(0x30808080), shape(c, color, radius), shape(c, WHITE, radius)));
    }

    static LinearLayout column(Context c) {
        final LinearLayout l = new LinearLayout(c);
        l.setOrientation(LinearLayout.VERTICAL);
        return l;
    }

    static LinearLayout row(Context c) {
        final LinearLayout l = new LinearLayout(c);
        l.setGravity(Gravity.CENTER_VERTICAL);
        return l;
    }

    static LinearLayout card(Context c) {
        final LinearLayout l = column(c);
        l.setBackground(shape(c, c.getColor(R.color.card), 24));
        l.setClipToOutline(true);
        return l;
    }

    static LinearLayout.LayoutParams at(Context c, int w, int h, float weight, int above) {
        final LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h, weight);
        p.topMargin = dp(c, above);
        return p;
    }

    /** An icon on a round patch. */
    static ImageView disc(Context c, int what, int color, int size) {
        final ImageView i = icon(c, what, WHITE);
        i.setBackground(shape(c, color, size / 2f));
        final int pad = dp(c, size / 4.5f);
        i.setPadding(pad, pad, pad, pad);
        i.setLayoutParams(new LinearLayout.LayoutParams(dp(c, size), dp(c, size)));
        return i;
    }

    static TextView button(Context c, String s, int color, int ink, View.OnClickListener tap) {
        final TextView b = text(c, s, 17, ink, true);
        b.setGravity(Gravity.CENTER);
        b.setMinHeight(dp(c, 54));
        b.setPadding(dp(c, 24), dp(c, 12), dp(c, 24), dp(c, 12));
        back(b, color, 27);
        b.setOnClickListener(tap);
        b.setAccessibilityDelegate(new View.AccessibilityDelegate() {
            @Override
            public void onInitializeAccessibilityNodeInfo(View v, android.view.accessibility.AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(v, info);
                info.setClassName("android.widget.Button");
            }
        });
        return b;
    }

    /** Keeps v clear of the status bar, the camera hole and the gesture bar. */
    static void inset(View v, int pad) {
        v.setPadding(pad, pad, pad, pad);
        if (Build.VERSION.SDK_INT < 30) return;
        v.setOnApplyWindowInsetsListener((view, insets) -> {
            final android.graphics.Insets bars = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            view.setPadding(pad + bars.left, pad + bars.top, pad + bars.right, pad + bars.bottom);
            return insets;
        });
    }

    /** A page that scrolls, not wider than is easy to read on a tablet. */
    static void page(Activity a, View what) {
        final ScrollView scroll = new ScrollView(a);
        scroll.setBackgroundColor(a.getColor(R.color.page));
        scroll.setClipToPadding(false);
        scroll.setVerticalScrollBarEnabled(true);  // says that there is more below
        scroll.setScrollbarFadingEnabled(false);
        final int wide = a.getResources().getDisplayMetrics().widthPixels, most = dp(a, 560);
        scroll.addView(what, new FrameLayout.LayoutParams(wide > most ? most : FILL, WRAP, Gravity.CENTER_HORIZONTAL));
        inset(scroll, dp(a, 16));
        a.setContentView(scroll);
    }
}
