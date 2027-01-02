package io.github.tomtombombadil.stickyvault;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** One page: on / off, Android's Bluetooth settings, and what happened. */
public final class MainActivity extends Activity {
    private TextView status;
    private final Handler timer = new Handler(Looper.getMainLooper());
    private final Runnable measure = this::measure;
    private TextView history;
    private Button power;
    private Button lock;
    private Button scan;
    private TextView key;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        final int pad = Math.round(20 * getResources().getDisplayMetrics().density);
        final LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        final TextView what = new TextView(this);
        what.setText("Lock your Sticky with the button above, or with the button in this app's notification.\n\n"
                + "This phone can also be half of the Sticky's key, so that the PIN alone no longer opens it: on the "
                + "Sticky, Lock Settings, Unlock With. The key never leaves this phone. If you uninstall the app it "
                + "is gone, and the Sticky needs your master password.\n\n1. Pair the Sticky in Bluetooth settings.\n"
                + "2. Tap Start.\n3. Close the app and use the phone as always.");
        what.setTextSize(16);
        status = new TextView(this);
        status.setTextSize(18);
        status.setPadding(0, pad, 0, pad);
        power = new Button(this);
        power.setOnClickListener(v -> toggle());
        lock = new Button(this);
        lock.setTextSize(28);
        lock.setAllCaps(false);
        lock.setTextColor(0xFFFFFFFF);
        lock.setMinHeight(8 * pad);
        lock.setOnClickListener(v -> startForegroundService(LinkService.lockIntent(this)));
        key = new TextView(this);
        key.setTextSize(22);
        key.setTextColor(0xFFFFFFFF);
        key.setGravity(Gravity.CENTER_VERTICAL);
        key.setCompoundDrawablesRelativeWithIntrinsicBounds(R.drawable.key, 0, 0, 0);
        key.setCompoundDrawablePadding(pad);
        key.setPadding(pad, pad, pad, pad);
        key.setOnClickListener(v -> {
            if (!LinkService.isOn(this)) return;
            if (LinkService.notAKey()) explainKey();
            else if (LinkService.isAKey()) explain("Keep this app installed", KEEP);
            else if (LinkService.keyLost()) explain("This phone's key was deleted", LOST);
        });
        scan = new Button(this);
        scan.setText("Scan the 2FA QR code");
        scan.setTextSize(28);
        scan.setAllCaps(false);
        scan.setTextColor(0xFFFFFFFF);
        scan.setMinHeight(6 * pad);
        scan.setBackgroundTintList(ColorStateList.valueOf(0xFF1B5FAA));
        scan.setOnClickListener(v -> startActivity(new Intent(this, ScanActivity.class)));
        final Button bluetooth = new Button(this);
        bluetooth.setText("Bluetooth settings");
        bluetooth.setOnClickListener(v -> startActivity(new Intent(Settings.ACTION_BLUETOOTH_SETTINGS)));
        history = new TextView(this);
        history.setPadding(0, pad, 0, 0);
        for (View v : new View[] {scan, lock, key, status, what, power, bluetooth, history}) page.addView(v);
        final ScrollView scroll = new ScrollView(this);
        scroll.addView(page);
        scroll.setPadding(pad, pad, pad, pad);
        if (Build.VERSION.SDK_INT >= 30) {
            // Android 15 draws apps under the status bar.
            scroll.setOnApplyWindowInsetsListener((v, insets) -> {
                final android.graphics.Insets bars = insets.getInsets(WindowInsets.Type.systemBars());
                v.setPadding(pad + bars.left, pad + bars.top, pad + bars.right, pad + bars.bottom);
                return insets;
            });
        }
        setContentView(scroll);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (LinkService.isOn(this) && LinkService.allowed(this)) LinkService.start(this);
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

    private static final String KEEP =
            "The key exists only in this app on this phone. Uninstalling the app or clearing its storage deletes "
            + "the key for good.\n\n"
            + "To update, install the new version over this one. That keeps the key.\n\n"
            + "Before you uninstall or change phones, unlock the Sticky and turn the phone key off under "
            + "Lock Settings, Unlock With.";

    private static final String LOST =
            "The Sticky expects a key from this phone, but it's gone. Uninstalling the app or clearing its storage "
            + "deletes it, and it can't be brought back.\n\n"
            + "If another device is a key too, bring it near the Sticky and unlock as usual.\n\n"
            + "If not, open the Sticky with your master password and choose a new PIN. Then add this phone again "
            + "under Lock Settings, Unlock With.";

    private void explain(String title, String text) {
        new AlertDialog.Builder(this).setTitle(title).setMessage(text).setPositiveButton("OK", null).show();
    }

    private void explainKey() {
        new AlertDialog.Builder(this)
                .setTitle("Make this phone a key")
                .setMessage("The Sticky then opens only with your PIN and this phone nearby.\n\n"
                        + "First make sure you know your master password. It opens the Sticky if this phone is lost, its "
                        + "battery is empty or you uninstall this app. Uninstalling deletes the key for good.\n\n"
                        + "On the Sticky:\n"
                        + "1. Unlock it.\n"
                        + "2. On the home page, tap Lock Settings.\n"
                        + "3. Tap Unlock with.\n"
                        + "4. Tap Add Phone. If another device is a key already, tap Add Another Phone or Tablet and "
                        + "keep that device nearby.\n"
                        + "5. Enter your PIN. The Sticky restarts, and the key here turns green.")
                .setPositiveButton("OK", null)
                .show();
    }

    private void measure() {
        LinkService.measure();
        timer.postDelayed(measure, 2000);
    }

    private void toggle() {
        if (LinkService.isOn(this)) {
            LinkService.setOn(this, false);
            stopService(new Intent(this, LinkService.class));
        } else if (Build.VERSION.SDK_INT >= 33) {
            requestPermissions(new String[] {Manifest.permission.BLUETOOTH_CONNECT,
                    Manifest.permission.POST_NOTIFICATIONS}, 1);
        } else if (Build.VERSION.SDK_INT >= 31) {
            requestPermissions(new String[] {Manifest.permission.BLUETOOTH_CONNECT}, 1);
        } else {
            begin();
        }
        show();
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] names, int[] results) {
        if (LinkService.allowed(this)) begin();
        else status.setText("Without the Bluetooth permission the app can't answer the Sticky.");
    }

    private void begin() {
        LinkService.setOn(this, true);
        LinkService.start(this);
        show();
    }

    private void show() {
        final boolean on = LinkService.isOn(this);
        power.setText(on ? "Stop" : "Start");
        lock.setEnabled(on);
        lock.setText(on ? LinkService.lockButton() : "Off\nTap Start below");
        lock.setBackgroundTintList(ColorStateList.valueOf(on ? LinkService.lockColor() : 0xFF616161));
        scan.setVisibility(on && LinkService.scanWanted() ? View.VISIBLE : View.GONE);
        key.setText(on ? LinkService.keyText() : "Key: off");
        final GradientDrawable box = new GradientDrawable();
        box.setCornerRadius(key.getPaddingStart() / 2f);
        box.setColor(on ? LinkService.keyColor() : 0xFF616161);
        key.setBackground(box);
        status.setText((on ? LinkService.state : "Off")
                + (on && LinkService.signal != 0 ? "\nSignal: " + LinkService.signal + " dBm" : "")
                + (LinkService.lockResult.isEmpty() ? "" : "\n" + LinkService.lockResult)
                + "\nAnswers: " + LinkService.answers);
        history.setText(String.join("\n", LinkService.history));
    }
}
