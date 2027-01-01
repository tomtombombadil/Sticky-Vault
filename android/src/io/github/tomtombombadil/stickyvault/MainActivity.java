package io.github.tomtombombadil.stickyvault;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.view.View;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** One page: on / off, Android's Bluetooth settings, and what happened. */
public final class MainActivity extends Activity {
    private TextView status;
    private TextView history;
    private Button power;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        final int pad = Math.round(20 * getResources().getDisplayMetrics().density);
        final LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        final TextView what = new TextView(this);
        what.setText("This test measures how fast your phone answers the Sticky. It unlocks nothing and keeps no "
                + "secrets.\n\n1. Pair the Sticky in Bluetooth settings.\n2. Tap Start.\n3. Close the app and use the "
                + "phone as always.");
        what.setTextSize(16);
        status = new TextView(this);
        status.setTextSize(22);
        status.setPadding(0, pad, 0, pad);
        power = new Button(this);
        power.setOnClickListener(v -> toggle());
        final Button bluetooth = new Button(this);
        bluetooth.setText("Bluetooth settings");
        bluetooth.setOnClickListener(v -> startActivity(new Intent(Settings.ACTION_BLUETOOTH_SETTINGS)));
        history = new TextView(this);
        history.setPadding(0, pad, 0, 0);
        for (View v : new View[] {what, status, power, bluetooth, history}) page.addView(v);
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
        show();
    }

    @Override
    protected void onPause() {
        LinkService.onChange = null;
        super.onPause();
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
        status.setText((on ? LinkService.state : "Off") + "\nAnswers: " + LinkService.answers);
        history.setText(String.join("\n", LinkService.history));
    }
}
