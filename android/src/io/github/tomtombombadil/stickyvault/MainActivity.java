package io.github.tomtombombadil.stickyvault;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.StyleSpan;

/** The home page's actions. What it looks like: HomePage. */
public final class MainActivity extends Activity implements HomePage.Actions {
    private HomePage page;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        page = new HomePage(this, this);
        Ui.page(this, page);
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

    private void show() {
        page.show(LinkService.home(this));
    }

    private static final String KEEP =
            "Your Sticky opens only with your PIN and this phone nearby.\n\n"
            + "Keep this app installed. The key exists only in it: uninstalling the app or clearing its storage deletes "
            + "the key for good. To update, install the new version over this one.\n\n"
            + "Before you uninstall it or change phones, unlock the Sticky and turn the phone key off: Lock Settings, "
            + "Unlock with.";

    private static final String LOST =
            "The Sticky expects a key from this phone, but it's gone. Uninstalling the app or clearing its storage "
            + "deletes it, and it can't be brought back.\n\n"
            + "If another device is a key too, bring it near the Sticky and unlock as usual.\n\n"
            + "If not, open the Sticky with your master password and choose a new PIN. Then add this phone again: "
            + "Lock Settings, Unlock with.";

    private static final String MAKE =
            "The Sticky then opens only with your PIN and this phone nearby.\n\n"
            + "First make sure you know your master password. It opens the Sticky if this phone is lost, its "
            + "battery is empty or you uninstall this app.\n\n"
            + "On the Sticky:\n"
            + "1. Unlock it and tap Lock Settings.\n"
            + "2. Tap Unlock with, then Add Phone.\n"
            + "3. Enter your PIN. The Sticky restarts, and the key here turns green.\n\n"
            + "If another device is a key already, tap Add Another Phone or Tablet and keep that device nearby.";

    private static final String HELP =
            "Lock\nRed means the Sticky is open: tap to lock it. The app can't unlock it. The notification has a lock "
            + "button too.\n\n"
            + "Walk away\nThe Sticky can lock itself when your phone leaves. Choose how far on the Sticky: Lock Settings, "
            + "Lock when phone.\n\n"
            + "Phone key\nYour PIN then works only with this phone nearby. The key is made in this phone's secure hardware "
            + "and never leaves it.\n\n"
            + "Ask before unlocking\nA switch here, once this phone is a key. Each unlock then also needs your tap on this phone, so "
            + "nobody can use its key without you noticing.\n\n"
            + "2FA codes\nOn the Sticky, tap 2FA Codes, then Add Code. A blue button appears here. The code goes to the "
            + "Sticky and isn't kept on this phone.\n\n"
            + "Your passwords never come to this phone, and the app has no access to the internet.";

    /** The first line of each part in bold, if it has more lines. */
    private static CharSequence headings(String text) {
        final SpannableStringBuilder out = new SpannableStringBuilder(text);
        for (int at = 0; at >= 0 && at < text.length(); ) {
            final int line = text.indexOf('\n', at), part = text.indexOf("\n\n", at);
            if (line > 0 && line != part) out.setSpan(new StyleSpan(Typeface.BOLD), at, line, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            at = part < 0 ? -1 : part + 2;
        }
        return out;
    }

    private void explain(String title, CharSequence text) {
        new AlertDialog.Builder(this).setTitle(title).setMessage(text).setPositiveButton("OK", null).show();
    }

    @Override
    public void lock() {
        startForegroundService(LinkService.lockIntent(this));
    }

    @Override
    public void scan() {
        startActivity(new Intent(this, ScanActivity.class));
    }

    @Override
    public void key() {
        final HomeState s = LinkService.home(this);
        if (s.key == HomeState.A_KEY) explain("This phone is a key", KEEP);
        else if (s.key == HomeState.KEY_LOST) explain("This phone's key was deleted", LOST);
        else explain("Make this phone a key", MAKE);
    }

    private static final String ASK =
            "When someone starts to type on the Sticky's keypad, this phone asks: Unlock or No. Without your tap, the right PIN "
            + "doesn't open it.\n\n"
            + "Your Sticky needs version 0.33.0 for this. An older one waits only 10 seconds for you.\n\n"
            + "If another phone or tablet is a key too, turn this on there as well: one that doesn't ask answers right away.";

    @Override
    public void ask(boolean on) {
        if (on && !LinkService.canPopUp(this)) {
            new AlertDialog.Builder(this).setTitle("Notifications are off")
                    .setMessage("The question has to pop up when the app is closed. Allow notifications for Sticky Vault, and in "
                            + "there \"Ask before unlocking\" with pop-up. Then turn this on.")
                    .setPositiveButton("Open settings", (d, w) -> startActivity(new Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS)
                            .putExtra(Settings.EXTRA_APP_PACKAGE, getPackageName())))
                    .setNegativeButton("Cancel", null).show();
            return;
        }
        LinkService.setAsksFirst(this, on);
        show();
        if (on) explain("This phone asks you first", ASK);
    }

    @Override
    public void help() {
        explain("How it works", headings(HELP));
    }

    @Override
    public void details() {
        startActivity(new Intent(this, DetailsActivity.class));
    }

    @Override
    public void fix(int problem) {
        if (problem == HomeState.NO_PERMISSION) {
            startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", getPackageName(), null)));
        } else {
            startActivity(new Intent(Settings.ACTION_BLUETOOTH_SETTINGS));
        }
    }

    @Override
    public void power(boolean on) {
        if (!on) {
            final boolean key = LinkService.home(this).key == HomeState.A_KEY;
            new AlertDialog.Builder(this)
                    .setTitle("Turn the app off?")
                    .setMessage(key ? "This phone is a key: while the app is off, your PIN doesn't open the Sticky. Only your "
                            + "master password does.\n\nThe Sticky also won't lock when you walk away."
                            : "The Sticky then doesn't lock when you walk away, and you can't lock it from here.")
                    .setPositiveButton("Turn off", (d, w) -> {
                        LinkService.setOn(this, false);
                        stopService(new Intent(this, LinkService.class));
                        show();
                    })
                    .setNegativeButton("Keep it on", null)
                    .show();
        } else if (Build.VERSION.SDK_INT >= 33) {
            requestPermissions(new String[] {Manifest.permission.BLUETOOTH_CONNECT,
                    Manifest.permission.POST_NOTIFICATIONS}, 1);
        } else if (Build.VERSION.SDK_INT >= 31) {
            requestPermissions(new String[] {Manifest.permission.BLUETOOTH_CONNECT}, 1);
        } else {
            begin();
        }
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] names, int[] results) {
        if (names.length > 0) begin();  // without it the page says what is missing
    }

    private void begin() {
        LinkService.setOn(this, true);
        if (LinkService.allowed(this)) LinkService.start(this);
        show();
    }
}
