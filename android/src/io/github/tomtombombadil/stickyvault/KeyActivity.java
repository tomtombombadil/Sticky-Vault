package io.github.tomtombombadil.stickyvault;

import android.app.Activity;
import android.nfc.NfcAdapter;
import android.nfc.Tag;
import android.nfc.TagLostException;
import android.nfc.tech.IsoDep;
import android.os.Bundle;
import android.text.InputType;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.View;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.Arrays;

/**
 * Hold your security key to the phone: to unlock the Sticky, or to add the key. The Sticky asks
 * (LinkService.keyAsk), the key answers, the phone only passes it on and keeps nothing.
 */
public final class KeyActivity extends Activity implements NfcAdapter.ReaderCallback {
    private static final int TYPING = 0, MAKE = 1, FIRST = 2, UNLOCK = 3, SENT = 4, OVER = 5;
    private volatile int step;
    private volatile String typed = "";  // the key's PIN, until the entry is made
    private volatile KeyAsk ask;
    private byte[] entry;
    private NfcAdapter nfc;
    static boolean demo;  // for screenshots on a simulated phone, which has no NFC
    private LinearLayout form;
    private ImageView disc;
    private TextView title, text, close;
    private EditText pin;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        ask = LinkService.keyAsk;
        if (ask == null) {
            finish();
            return;
        }
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        final int ink = getColor(R.color.ink), soft = getColor(R.color.soft);
        final LinearLayout page = Ui.column(this);
        page.setGravity(Gravity.CENTER_HORIZONTAL);
        disc = Ui.disc(this, R.drawable.key, getColor(R.color.act), 96);
        final LinearLayout.LayoutParams at = new LinearLayout.LayoutParams(Ui.dp(this, 96), Ui.dp(this, 96));
        at.topMargin = Ui.dp(this, 24);
        page.addView(disc, at);
        title = Ui.text(this, "", 26, ink, true);
        title.setGravity(Gravity.CENTER);
        page.addView(title, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 18));
        text = Ui.text(this, "", 18, soft, false);
        text.setGravity(Gravity.CENTER);
        text.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        page.addView(text, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 8));
        form = Ui.column(this);
        pad(ink, soft);
        page.addView(form, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 12));
        close = Ui.button(this, "Cancel", getColor(R.color.line), ink, v -> finish());
        page.addView(close, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 14));
        Ui.page(this, page);

        nfc = NfcAdapter.getDefaultAdapter(this);
        LinkService.keyEnd = this::ended;
        if (nfc == null && !demo) show(OVER, "No NFC", "This phone can't read security keys.");
        else if (ask.add) show(TYPING, "Add a security key", "Type the security key's own PIN. You need it only this once.");
        else show(UNLOCK, "Hold your security key here", nfcOn() ? "Flat against the back of the phone, near the top."
                : "NFC is off. Turn it on in Android's settings.");
    }

    /** Our own number pad: with the Sticky connected, Android may take it for a keyboard and hide its own. */
    private void pad(int ink, int soft) {
        pin = new EditText(this);
        pin.setHint("Security key's PIN");
        pin.setGravity(Gravity.CENTER);
        pin.setTextSize(24);
        pin.setTextColor(ink);
        pin.setHintTextColor(soft);
        pin.setSaveEnabled(false);
        pin.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        pin.setInputType(InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_VARIATION_PASSWORD);
        form.addView(pin);
        for (String keys : new String[] {"123", "456", "789", "A0<"}) {
            final LinearLayout row = Ui.row(this);
            for (char c : keys.toCharArray()) {
                final TextView k = Ui.button(this, c == '<' ? "Delete" : c == 'A' ? "Letters" : String.valueOf(c), getColor(R.color.card), ink, v -> press(c));
                k.setPadding(0, k.getPaddingTop(), 0, k.getPaddingBottom());
                final LinearLayout.LayoutParams at = new LinearLayout.LayoutParams(0, Ui.WRAP, 1);
                at.setMargins(Ui.dp(this, 3), 0, Ui.dp(this, 3), 0);
                row.addView(k, at);
            }
            form.addView(row, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 6));
        }
        form.addView(Ui.button(this, "Next", getColor(R.color.act), Ui.WHITE, v -> next()), Ui.at(this, Ui.FILL, Ui.WRAP, 0, 14));
        form.addView(Ui.button(this, "My key has no PIN", getColor(R.color.line), ink, v -> {
            pin.getText().clear();
            next();
        }), Ui.at(this, Ui.FILL, Ui.WRAP, 0, 8));
    }

    private boolean nfcOn() {
        return demo || nfc.isEnabled();
    }

    private void press(char c) {
        final int n = pin.length();
        if (c == 'A') {
            pin.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
            pin.requestFocus();
            getSystemService(InputMethodManager.class).showSoftInput(pin, 0);
        } else if (c != '<') pin.getText().append(c);
        else if (n > 0) pin.getText().delete(n - 1, n);
    }

    private void next() {
        getSystemService(InputMethodManager.class).hideSoftInputFromWindow(pin.getWindowToken(), 0);
        typed = pin.getText().toString();
        show(MAKE, "Hold the key here", nfcOn() ? "1 of 2: flat against the back of the phone, near the top. Hold still until it buzzes."
                : "NFC is off. Turn it on in Android's settings.");
    }

    private void show(int then, String head, String what) {
        step = then;
        title.setText(head);
        text.setText(what);
        form.setVisibility(then == TYPING ? View.VISIBLE : View.GONE);
        disc.setVisibility(then == TYPING ? View.GONE : View.VISIBLE);
        if (then != TYPING) pin.getText().clear();
        if (then != MAKE) typed = "";
        close.setText(then == OVER ? "Close" : "Cancel");
    }

    private void later(int then, String head, String what) {
        runOnUiThread(() -> {
            if (step == OVER) return;
            title.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
            show(then, head, what);
        });
    }

    /** The Sticky said how it ended; `problem` if it never got there. */
    private void ended(int how, String problem) {
        final boolean add = ask.add;
        if (how == LinkService.KEY_WORKED) {
            disc.setBackground(Ui.shape(this, getColor(R.color.good), 48));
            show(OVER, add ? "Key added" : "Unlocked", add ? "From now on your PIN and this key open your Sticky. It restarts now." : "");
            if (!add) title.postDelayed(this::finish, 1200);
            return;
        }
        disc.setBackground(Ui.shape(this, getColor(R.color.bad), 48));
        show(OVER, add ? "Not added" : "Not unlocked", problem != null ? problem
                : how == LinkService.KEY_FAILED ? "Your Sticky shows why." : "The Sticky stopped waiting.");
    }

    @Override
    protected void onResume() {
        super.onResume();
        // Without the last flag Android opens the web page a YubiKey offers.
        if (nfc != null) nfc.enableReaderMode(this, this, NfcAdapter.FLAG_READER_NFC_A | NfcAdapter.FLAG_READER_NFC_B
                | NfcAdapter.FLAG_READER_SKIP_NDEF_CHECK, null);
    }

    @Override
    protected void onPause() {
        if (nfc != null) nfc.disableReaderMode(this);
        if (isFinishing()) LinkService.leaveKey();  // does nothing if it is over
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (ask != null) LinkService.keyEnd = null;
        typed = "";
        super.onDestroy();
    }

    /** On a thread of its own, once each time a key comes near. */
    @Override
    public void onTagDiscovered(Tag tag) {
        final int now = step;
        if (now != MAKE && now != FIRST && now != UNLOCK) return;
        final IsoDep card = IsoDep.get(tag);
        if (card == null) {
            later(now, "Not a security key", "Hold a FIDO2 security key to the phone.");
            return;
        }
        SecurityKey key = null;
        try {
            card.connect();
            card.setTimeout(10000);
            key = new SecurityKey(card::transceive);
            if (now == MAKE) make(key);
            else if (now == FIRST) first(key);
            else unlock(key);
        } catch (SecurityKey.Refused e) {
            refused(now, key, e);
        } catch (TagLostException e) {
            later(now, "It moved too soon", "Hold the key still against the phone until it buzzes.");
        } catch (Exception e) {
            later(now, "Try again", (e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage()) + ". Take the key away and hold it here again.");
        } finally {
            try {
                card.close();
            } catch (java.io.IOException e) {
                // Gone already.
            }
        }
    }

    private void make(SecurityKey key) throws Exception {
        final String secret = typed;
        if (!key.hasSecret) later(MAKE, "This key can't do it", "It is too old or too simple. Use another one.");
        else if (key.hasPin && secret.length() < 4) later(TYPING, "This key has a PIN", "Type the security key's own PIN. You need it only this once.");
        else {
            entry = key.make(secret);
            later(FIRST, "Now once more", "2 of 2: take the key away, then hold it here again.");
        }
    }

    private void first(SecurityKey key) throws Exception {
        final KeyAsk.One one = ask.keys.get(0);
        send(ask.added(entry, key.ask(entry, one.now, one.next)));
    }

    private void unlock(SecurityKey key) throws Exception {
        for (int i = 0; i < ask.keys.size(); i++) {
            final KeyAsk.One one = ask.keys.get(i);
            try {
                send(ask.unlock(i, key.ask(one.entry, one.now, one.next)));
                return;
            } catch (SecurityKey.Refused e) {
                if (e.code != SecurityKey.Refused.NOT_HERE) throw e;
            }
        }
        later(UNLOCK, "Your Sticky doesn't know this key", "Hold one here that you added to it.");
    }

    private void send(byte[] answer) {
        later(SENT, "One moment\u2026", "You can take the key away.");
        runOnUiThread(() -> {
            LinkService.sendKey(answer);
            Arrays.fill(answer, (byte) 0);
        });
    }

    private void refused(int now, SecurityKey key, SecurityKey.Refused e) {
        if (e.code == SecurityKey.Refused.PIN_BLOCKED) {
            later(TYPING, "This key is blocked", "Too many wrong PINs. It works again only after a reset, which deletes what is on it.");
        } else if (e.code == SecurityKey.Refused.PIN_PAUSED) {
            later(TYPING, "Too many wrong PINs in a row", "Take the key away, then type the right PIN.");
        } else if (e.code == SecurityKey.Refused.PIN_WRONG) {
            int left = -1;
            try {
                left = key.pinTries();
            } catch (java.io.IOException x) {
                // Then without the number.
            }
            later(TYPING, "Wrong PIN", "That isn't this security key's PIN." + (left >= 0 ? " " + left + " tries left, then the key blocks itself." : ""));
        } else if (e.code == SecurityKey.Refused.NOT_HERE) {
            later(now, "Another key?", "Hold the same key here as the first time.");
        } else {
            later(now, "Try again", e.getMessage() + ". Take the key away and hold it here again.");
        }
    }
}
