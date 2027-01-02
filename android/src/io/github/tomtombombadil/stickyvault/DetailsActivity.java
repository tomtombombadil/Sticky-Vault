package io.github.tomtombombadil.stickyvault;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.View;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

/** For troubleshooting: the connection, its signal, and what happened lately. No secrets. */
public final class DetailsActivity extends Activity {
    private final Handler timer = new Handler(Looper.getMainLooper());
    private final Runnable measure = this::measure;
    private TextView facts, events;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        final int ink = getColor(R.color.ink), soft = getColor(R.color.soft);
        final LinearLayout page = Ui.column(this);
        final LinearLayout top = Ui.row(this);
        final ImageView back = Ui.icon(this, R.drawable.back, ink);
        final int pad = Ui.dp(this, 12);
        back.setPadding(pad, pad, pad, pad);
        back.setContentDescription("Back");
        Ui.back(back, 0, 24);
        back.setOnClickListener(v -> finish());
        top.addView(back, new LinearLayout.LayoutParams(Ui.dp(this, 48), Ui.dp(this, 48)));
        final TextView title = Ui.text(this, "Details", 24, ink, true);
        title.setPadding(Ui.dp(this, 8), 0, 0, 0);
        top.addView(title);
        page.addView(top);
        facts = card(page, 16, ink);
        final TextView keyboard = Ui.button(this, "Phone keyboard missing?", getColor(R.color.card), ink, v -> keyboard());
        page.addView(keyboard, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 14));
        events = card(page, 13, soft);
        events.setTypeface(Typeface.MONOSPACE);
        page.addView(Ui.button(this, "Copy", getColor(R.color.act), Ui.WHITE, this::copy), Ui.at(this, Ui.FILL, Ui.WRAP, 0, 14));
        Ui.page(this, page);
    }

    private TextView card(LinearLayout page, float size, int color) {
        final TextView t = Ui.text(this, "", size, color, false);
        final int pad = Ui.dp(this, 20);
        t.setPadding(pad, pad, pad, pad);
        t.setBackground(Ui.shape(this, getColor(R.color.card), 24));
        page.addView(t, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 14));
        return t;
    }

    private void copy(View v) {
        getSystemService(ClipboardManager.class).setPrimaryClip(
                ClipData.newPlainText("Sticky Vault details", facts.getText() + "\n\n" + events.getText()));
        ((TextView) v).setText("Copied");
    }

    /** Android takes the Sticky for a keyboard and may hide its own. Only its owner can change that, in Android's settings. */
    private void keyboard() {
        new AlertDialog.Builder(this).setTitle("Phone keyboard missing?")
                .setMessage("While the Sticky is connected, Android may think you have a real keyboard and hide the one on the screen.\n\n"
                        + "To get it back, look in the settings for \"Physical keyboard\" and turn on \"Use on-screen keyboard\" or "
                        + "\"Show on-screen keyboard\". The name differs from phone to phone, and a few phones don't have this switch.")
                .setPositiveButton("Open settings", (d, w) -> openKeyboardSettings())
                .setNegativeButton("Cancel", null).show();
    }

    private void openKeyboardSettings() {
        // The page itself, else the nearest one: phone makers may leave pages out.
        for (String page : new String[] {Settings.ACTION_HARD_KEYBOARD_SETTINGS, Settings.ACTION_INPUT_METHOD_SETTINGS, Settings.ACTION_SETTINGS}) {
            try {
                startActivity(new Intent(page));
                return;
            } catch (ActivityNotFoundException | SecurityException e) {
                // Not on this phone: the next one.
            }
        }
    }

    private String version() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (PackageManager.NameNotFoundException e) {
            return "?";
        }
    }

    private void show() {
        facts.setText("App " + version() + ", Android " + Build.VERSION.RELEASE + ", " + Build.MODEL
                + "\n" + (LinkService.isOn(this) ? LinkService.state : "Off")
                + (LinkService.signal != 0 ? "\nSignal: " + LinkService.signal + " dBm" : "")
                + "\nQuestions answered: " + LinkService.answers);
        events.setText(LinkService.history.isEmpty() ? "Nothing happened yet" : String.join("\n", LinkService.history));
    }

    private void measure() {
        LinkService.measure();
        timer.postDelayed(measure, 2000);
    }

    @Override
    protected void onResume() {
        super.onResume();
        LinkService.onChange = this::show;
        measure();
        show();
    }

    @Override
    protected void onPause() {
        LinkService.onChange = null;
        timer.removeCallbacks(measure);
        super.onPause();
    }
}
