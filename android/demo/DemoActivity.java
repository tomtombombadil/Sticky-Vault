package io.github.tomtombombadil.stickyvault;

import android.app.Activity;
import android.os.Bundle;

/** Shows one state of a page, for screenshots (build.sh with DEMO=1, never in a release). */
public final class DemoActivity extends Activity implements HomePage.Actions {
    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        final String what = String.valueOf(getIntent().getStringExtra("show"));
        if (what.equals("camera")) {
            final ScanLook look = new ScanLook(this, v -> finish());
            look.setBackgroundColor(0xFF6E7B86);
            setContentView(look);
            return;
        }
        if (what.startsWith("result")) {
            setContentView(ScanLook.result(this, what.equals("result_added"), what.equals("result_added")
                    ? "It's on your Sticky now, ready to use." : "The Sticky stopped waiting for a code. Tap Add Code on it and try again.",
                    v -> finish(), what.equals("result_added") ? null : v -> finish()));
            return;
        }
        if (what.startsWith("key_")) {
            final byte[] add = new byte[65], unlock = new byte[2 + 65 + 64];
            add[0] = 2;
            unlock[0] = unlock[1] = 1;
            unlock[66] = 64;
            try {
                LinkService.keyAsk = new KeyAsk(what.equals("key_add") ? add : unlock);
            } catch (java.io.IOException e) {
                throw new IllegalStateException(e);
            }
            KeyActivity.demo = true;
            startActivity(new android.content.Intent(this, KeyActivity.class));
            if (what.equals("key_failed")) getWindow().getDecorView().postDelayed(() -> LinkService.keyEnd.ended(LinkService.KEY_FAILED, null), 1000);
            return;
        }
        final HomeState s = new HomeState();
        s.on = !what.equals("off");
        s.live = true;
        s.since = "2:05 PM";
        s.lock = HomeState.LOCKED;
        s.key = HomeState.A_KEY;
        if (what.equals("unlocked") || what.equals("locking") || what.equals("moving") || what.equals("scan") || what.equals("failed")) s.lock = HomeState.UNLOCKED;
        if (what.equals("unlocked")) s.key = HomeState.NOT_A_KEY;
        if (what.equals("locking")) s.locking = true;
        if (what.equals("scan")) s.scan = true;
        if (what.equals("tap")) s.tap = true;
        if (what.equals("failed")) s.notice = "Not locked: the connection to the Sticky broke.";
        if (what.equals("lost")) s.key = HomeState.KEY_LOST;
        if (what.equals("away")) s.live = false;
        if (what.equals("pair")) {
            s.live = false;
            s.problem = HomeState.NOT_PAIRED;
        }
        final HomePage page = new HomePage(this, this);
        Ui.page(this, page);
        page.show(s);
        if (!what.equals("moving")) return;
        // Tapped, confirmed, unlocked again, tapped, and then it fails.
        page.postDelayed(() -> { s.locking = true; page.show(s); }, 2000);
        page.postDelayed(() -> { s.locking = false; s.lock = HomeState.LOCKED; page.show(s); }, 2300);
        page.postDelayed(() -> { s.lock = HomeState.UNLOCKED; page.show(s); }, 5500);
        page.postDelayed(() -> { s.locking = true; page.show(s); }, 8000);
        page.postDelayed(() -> { s.locking = false; s.notice = "Not locked: the connection to the Sticky broke."; page.show(s); }, 9500);
    }

    @Override public void lock() {}
    @Override public void scan() {}
    @Override public void key() {}
    @Override public void power(boolean on) {}
    @Override public void fix(int problem) {}
    @Override public void help() {}
    @Override public void details() {}
}
