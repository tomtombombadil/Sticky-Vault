package io.github.tomtombombadil.stickyvault;

import java.util.Arrays;

/**
 * "Ask before unlocking": which of the Sticky's questions wait for the owner's tap. Times in
 * ms, of a clock that only goes forward.
 */
final class UnlockAsk {
    static final int ANSWER = 0;  // the owner just said yes to this very question
    static final int WAITS = 1;   // the owner is being asked already
    static final int NEW = 2;     // ask the owner now
    static final long LIMIT = 45000;  // as long as the Sticky waits (OWNER_MS in ble_keyboard.c)
    /** So that a wrong PIN, or adding a phone (two questions), needs one tap only. */
    static final long AGAIN = 30000;

    private byte[] open;  // waits for a tap...
    private long since;   // ...since
    private byte[] yes;   // the last one that got a yes...
    private long yesAt;   // ...at

    /** question: the Sticky's message. Its first byte only says if a key may be made. */
    int asked(byte[] question, long now) {
        if (same(question, yes) && now - yesAt < AGAIN) return ANSWER;
        if (same(question, open) && now - since < LIMIT) return WAITS;
        open = question.clone();
        since = now;
        return NEW;
    }

    private static boolean same(byte[] a, byte[] b) {
        return b != null && Arrays.equals(Arrays.copyOfRange(a, 1, a.length), Arrays.copyOfRange(b, 1, b.length));
    }

    boolean waits(long now) {
        return open != null && now - since < LIMIT;
    }

    /** The owner said yes. The question to answer now, or null: too late. */
    byte[] yes(long now) {
        final byte[] question = waits(now) ? open : null;
        open = null;
        if (question != null) {
            yes = question;
            yesAt = now;
        }
        return question;
    }

    /** The owner said no, or the Sticky stopped waiting. */
    void over() {
        open = null;
    }

    /** The connection ended. Whoever connects next needs a new yes. */
    void forget() {
        open = null;
        yes = null;
    }
}
