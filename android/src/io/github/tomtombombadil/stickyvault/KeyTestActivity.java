package io.github.tomtombombadil.stickyvault;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.nfc.NfcAdapter;
import android.nfc.Tag;
import android.nfc.TagLostException;
import android.nfc.tech.IsoDep;
import android.os.Build;
import android.os.Bundle;
import android.text.InputType;
import android.view.HapticFeedbackConstants;
import android.view.View;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.security.SecureRandom;
import java.util.Arrays;

/** Does a security key work with this phone, and is a tap enough without the key's PIN? Nothing is kept. */
public final class KeyTestActivity extends Activity implements NfcAdapter.ReaderCallback {
    private NfcAdapter nfc;
    private TextView now, results, start;
    private EditText pin;
    private int step;  // 0 = not started, else which tap is next
    private byte[] entry, next;
    private final byte[][] question = new byte[3][32];
    private long took;
    private String about = "";

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        final int ink = getColor(R.color.ink), soft = getColor(R.color.soft), pad = Ui.dp(this, 20);
        final LinearLayout page = Ui.column(this);
        page.addView(Ui.text(this, "Security key test", 24, ink, true));
        page.addView(Ui.text(this, "Hold the key flat against the back of the phone, near the top, until it says so. "
                + "It makes a test entry and changes nothing else on the key.", 16, soft, false), Ui.at(this, Ui.FILL, Ui.WRAP, 0, 8));
        pin = new EditText(this);
        pin.setHint("The key's own PIN");
        pin.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        pin.setTextColor(ink);
        pin.setHintTextColor(soft);
        pin.setSaveEnabled(false);
        pin.setImportantForAutofill(EditText.IMPORTANT_FOR_AUTOFILL_NO);
        page.addView(pin, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 14));
        // Our own number pad: with the Sticky connected, Android takes it for a keyboard and hides its own.
        for (String keys : new String[] {"123", "456", "789", " 0<"}) {
            final LinearLayout row = Ui.row(this);
            for (char c : keys.toCharArray()) {
                final TextView k = Ui.button(this, c == '<' ? "Delete" : String.valueOf(c), getColor(R.color.line), ink, v -> press(c));
                if (c == ' ') k.setVisibility(View.INVISIBLE);
                final LinearLayout.LayoutParams at = new LinearLayout.LayoutParams(0, Ui.WRAP, 1);
                at.setMargins(Ui.dp(this, 3), 0, Ui.dp(this, 3), 0);
                row.addView(k, at);
            }
            page.addView(row, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 6));
        }
        start = Ui.button(this, "Start", getColor(R.color.act), Ui.WHITE, v -> start());
        page.addView(start, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 14));
        now = Ui.text(this, "", 20, ink, true);
        now.setPadding(pad, pad, pad, pad);
        now.setBackground(Ui.shape(this, getColor(R.color.card), 24));
        page.addView(now, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 14));
        results = Ui.text(this, "", 16, ink, false);
        page.addView(results, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 14));
        page.addView(Ui.button(this, "Copy results", getColor(R.color.line), ink, v -> {
            getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("Security key test",
                    results.getText() + "\n" + Build.MODEL + ", Android " + Build.VERSION.RELEASE));
            ((TextView) v).setText("Copied");
        }), Ui.at(this, Ui.FILL, Ui.WRAP, 0, 14));
        Ui.page(this, page);
        nfc = NfcAdapter.getDefaultAdapter(this);
        say(nfc == null ? "This phone has no NFC." : !nfc.isEnabled() ? "NFC is off. Turn it on in Android's settings." : "Type the key's PIN, then tap Start.");
        if (nfc == null) start.setEnabled(false);
    }

    private void say(String what) {
        now.setText(what);
    }

    private void press(char c) {
        final int n = pin.length();
        if (c != '<') pin.getText().append(c);
        else if (n > 0) pin.getText().delete(n - 1, n);
    }

    private void start() {
        new SecureRandom().nextBytes(question[0]);
        new SecureRandom().nextBytes(question[1]);
        new SecureRandom().nextBytes(question[2]);
        getSystemService(InputMethodManager.class).hideSoftInputFromWindow(pin.getWindowToken(), 0);
        entry = next = null;
        step = 1;
        say("1 of 3: hold the key to the phone.");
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
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        pin.getText().clear();
        super.onDestroy();
    }

    /** On a thread of its own, once each time a key comes near. */
    @Override
    public void onTagDiscovered(Tag tag) {
        final IsoDep card = IsoDep.get(tag);
        final String[] typed = new String[1];
        final int[] which = new int[1];
        final Object gate = new Object();
        synchronized (gate) {
            runOnUiThread(() -> {
                synchronized (gate) {
                    typed[0] = pin.getText().toString();
                    which[0] = step;
                    if (step > 0) say("Keep holding it\u2026");
                    gate.notifyAll();
                }
            });
            try {
                while (typed[0] == null) gate.wait();
            } catch (InterruptedException e) {
                return;
            }
        }
        if (which[0] == 0) return;
        if (card == null) {
            result("This is not a security key.", false);
            return;
        }
        SecurityKey key = null;
        try {
            card.connect();
            card.setTimeout(10000);
            final long t0 = System.nanoTime();
            key = new SecurityKey(card::transceive);
            if (which[0] == 1) {
                about = key.versions + (key.hasPin ? ", has a PIN" : ", no PIN");
                if (!key.hasSecret) {
                    result("No: this key doesn't have the feature. " + about, true);
                    return;
                }
                if (key.hasPin && typed[0].length() < 4) {
                    result("This key has a PIN. Type it above, then tap Start.", false);
                    return;
                }
                entry = key.make(typed[0]);
                to(2, "2 of 3: take the key away, then hold it to the phone again.");
            } else {
                final SecurityKey.Answer a = key.ask(entry, question[which[0] - 2], question[which[0] - 1]);
                took = (System.nanoTime() - t0) / 1000000;
                if (which[0] == 2) {
                    next = a.second;
                    to(3, "3 of 3: take it away and hold it there once more.");
                } else {
                    final boolean same = Arrays.equals(next, a.first) && !Arrays.equals(a.first, a.second);
                    result((same ? "Yes: a tap is enough" : "No: the answers differ") + (a.pinUsed ? " (the key checked a PIN or finger)" : "")
                            + ". One tap took " + took + " ms. Entry: " + entry.length + " bytes. " + about, true);
                }
            }
        } catch (SecurityKey.Refused e) {
            result(refused(key, e), which[0] > 1);
        } catch (TagLostException e) {
            to(which[0], "It moved too soon. Hold it still: " + which[0] + " of 3.");
        } catch (Exception e) {
            final String why = e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage();
            to(which[0], why + ". Take the key away and try again: " + which[0] + " of 3.");
        } finally {
            try {
                card.close();
            } catch (java.io.IOException e) {
                // Gone already.
            }
        }
    }

    private static String refused(SecurityKey key, SecurityKey.Refused e) {
        if (e.code == SecurityKey.Refused.PIN_BLOCKED) return "The key has blocked its PIN after too many wrong ones.";
        if (e.code == SecurityKey.Refused.PIN_PAUSED) return "Too many wrong PINs in a row. Take the key away, then start again.";
        if (e.code != SecurityKey.Refused.PIN_WRONG) return e.getMessage() + (e.code == SecurityKey.Refused.PIN_NEEDED ? ": it wants its PIN." : ".");
        int left = -1;
        try {
            left = key.pinTries();
        } catch (java.io.IOException x) {
            // Then without the number.
        }
        return "Wrong PIN for this key." + (left >= 0 ? " " + left + " tries left, then the key blocks itself." : "");
    }

    private void to(int then, String what) {
        runOnUiThread(() -> {
            if (then > 1) pin.getText().clear();
            step = then;
            now.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
            say(what);
        });
    }

    private void result(String what, boolean keep) {
        runOnUiThread(() -> {
            pin.getText().clear();
            step = 0;
            now.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
            say(what);
            if (keep) results.append((results.length() > 0 ? "\n\n" : "") + what);
        });
    }
}
