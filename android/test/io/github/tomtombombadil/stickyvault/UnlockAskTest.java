package io.github.tomtombombadil.stickyvault;

/** Run by CI with plain Java. */
public final class UnlockAskTest {
    private static int checks;

    private static void is(boolean ok, String what) {
        checks++;
        if (!ok) throw new AssertionError(what);
    }

    private static byte[] question(int kind, int fill) {
        final byte[] q = new byte[17];
        java.util.Arrays.fill(q, (byte) fill);
        q[0] = (byte) kind;
        return q;
    }

    public static void main(String[] args) {
        final byte[] q = question(0x20, 5), other = question(0x20, 6), make = question(0x23, 5);
        final UnlockAsk a = new UnlockAsk();
        is(a.yes(0) == null, "a yes to nothing");
        is(a.asked(q, 1000) == UnlockAsk.NEW, "first");
        is(a.asked(q, 2500) == UnlockAsk.WAITS, "the same, sent again");
        is(java.util.Arrays.equals(a.yes(5000), q), "yes");
        is(a.yes(5001) == null, "only once");
        is(a.asked(q, 6000) == UnlockAsk.ANSWER, "after a wrong PIN");
        is(a.asked(make, 6000) == UnlockAsk.ANSWER, "the same while adding");
        is(a.asked(other, 6000) == UnlockAsk.NEW, "another question needs its own yes");
        a.over();
        is(a.yes(6001) == null, "after no");
        is(a.asked(q, 5000 + UnlockAsk.AGAIN) == UnlockAsk.NEW, "a yes doesn't last");
        is(a.yes(5000 + UnlockAsk.AGAIN + UnlockAsk.LIMIT) == null, "too late");
        is(a.asked(q, 200000) == UnlockAsk.NEW, "asked again");
        is(a.asked(q, 200000 + UnlockAsk.LIMIT) == UnlockAsk.NEW, "and again after the limit");
        a.yes(200001 + UnlockAsk.LIMIT);
        a.forget();
        is(a.asked(q, 200002 + UnlockAsk.LIMIT) == UnlockAsk.NEW, "a new connection needs a new yes");
        a.forget();
        is(!a.waits(200003 + UnlockAsk.LIMIT), "nothing waits after the connection ended");
        // A no never gives an answer later.
        is(a.asked(q, 400000) == UnlockAsk.NEW, "asked");
        a.over();
        is(a.asked(q, 400001) == UnlockAsk.NEW, "after a no it must be asked again");
        System.out.println("unlock question: " + checks + " checks ok");
    }
}
