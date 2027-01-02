package io.github.tomtombombadil.stickyvault;

import android.animation.ArgbEvaluator;
import android.content.Context;
import android.content.res.ColorStateList;
import android.view.Gravity;
import android.view.View;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.Switch;
import android.widget.TextView;

/**
 * The home page. At a glance: is the Sticky locked (the big card: green, red to lock it, grey
 * when the app can't know; Tom, 2027-01-01), and is this phone a key. Draws only, decides nothing.
 */
final class HomePage extends LinearLayout {
    interface Actions {
        void lock();
        void scan();
        void key();
        void ask(boolean on);
        void power(boolean on);
        void fix(int problem);
        void help();
        void details();
    }

    private final LinearLayout welcome, hero, trouble, scan, key, more;
    private final View dot, askRow, askLine;
    private final TextView link, lockTitle, lockText, lockPill, notice, troubleTitle, troubleText, troubleButton, keyTitle, keyText;
    private final ImageView offline, troubleIcon, keyIcon;
    private final VaultView vault;
    private final Switch power, ask;
    private static final int PILL_GAP = 8;
    private HomeState now = new HomeState();
    private boolean moves;   // the door was on the screen, so a change may be seen
    private int heroColor;   // what the big card has now

    HomePage(Context c, Actions actions) {
        super(c);
        setOrientation(VERTICAL);
        final int ink = c.getColor(R.color.ink), soft = c.getColor(R.color.soft);

        // The name, and whether it is connected.
        final LinearLayout top = Ui.row(c);
        top.setPadding(Ui.dp(c, 6), Ui.dp(c, 6), Ui.dp(c, 6), Ui.dp(c, 14));
        top.addView(Ui.text(c, "Sticky Vault", 24, ink, true), new LayoutParams(0, Ui.WRAP, 1));
        final LinearLayout pill = Ui.row(c);
        pill.setBackground(Ui.shape(c, c.getColor(R.color.card), 20));
        pill.setPadding(Ui.dp(c, 12), Ui.dp(c, 7), Ui.dp(c, 14), Ui.dp(c, 7));
        dot = new View(c);
        pill.addView(dot, new LayoutParams(Ui.dp(c, 9), Ui.dp(c, 9)));
        link = Ui.text(c, "", 14, soft, true);
        link.setPadding(Ui.dp(c, 8), 0, 0, 0);
        pill.addView(link);
        top.addView(pill);
        addView(top);

        // First start, or turned off.
        welcome = Ui.column(c);
        final LinearLayout first = Ui.card(c);
        first.setPadding(Ui.dp(c, 24), Ui.dp(c, 28), Ui.dp(c, 24), Ui.dp(c, 24));
        first.addView(Ui.disc(c, R.drawable.locked, c.getColor(R.color.act), 64));
        first.addView(Ui.text(c, "Your phone guards your Sticky", 26, ink, true), Ui.at(c, Ui.FILL, Ui.WRAP, 0, 18));
        point(first, R.drawable.locked, "Lock it from here", "Or just walk away: it can lock itself when your phone leaves.");
        point(first, R.drawable.key, "Make your phone a key", "The PIN then works only with your phone nearby.");
        point(first, R.drawable.scan, "Add 2FA codes", "Scan a website's QR code. It goes straight to the Sticky.");
        welcome.addView(first);
        final LinearLayout steps = Ui.card(c);
        steps.setPadding(Ui.dp(c, 24), Ui.dp(c, 22), Ui.dp(c, 24), Ui.dp(c, 24));
        steps.addView(Ui.text(c, "Two steps to start", 19, ink, true));
        steps.addView(Ui.text(c, "1.  Pair the Sticky with this phone. On the Sticky: Connections, Pair New Device.", 16, soft, false),
                Ui.at(c, Ui.FILL, Ui.WRAP, 0, 10));
        steps.addView(Ui.button(c, "Open Bluetooth settings", c.getColor(R.color.line), ink, v -> actions.fix(HomeState.NOT_PAIRED)),
                Ui.at(c, Ui.FILL, Ui.WRAP, 0, 12));
        steps.addView(Ui.text(c, "2.  Turn the app on. It then works by itself, also when it's closed.", 16, soft, false),
                Ui.at(c, Ui.FILL, Ui.WRAP, 0, 20));
        steps.addView(Ui.button(c, "Turn on", c.getColor(R.color.act), Ui.WHITE, v -> actions.power(true)),
                Ui.at(c, Ui.FILL, Ui.WRAP, 0, 12));
        welcome.addView(steps, Ui.at(c, Ui.FILL, Ui.WRAP, 0, 14));
        addView(welcome);

        // Only while the Sticky waits for a code.
        scan = Ui.row(c);
        scan.setPadding(Ui.dp(c, 20), Ui.dp(c, 20), Ui.dp(c, 16), Ui.dp(c, 20));
        Ui.back(scan, c.getColor(R.color.act), 24);
        scan.addView(Ui.icon(c, R.drawable.scan, Ui.WHITE), new LayoutParams(Ui.dp(c, 44), Ui.dp(c, 44)));
        final LinearLayout words = Ui.column(c);
        words.setPadding(Ui.dp(c, 16), 0, 0, 0);
        words.addView(Ui.text(c, "Scan the 2FA QR code", 20, Ui.WHITE, true));
        words.addView(Ui.text(c, "Your Sticky is waiting for it", 15, 0xE6FFFFFF, false));
        scan.addView(words, new LayoutParams(0, Ui.WRAP, 1));
        scan.addView(Ui.icon(c, R.drawable.next, Ui.WHITE), new LayoutParams(Ui.dp(c, 24), Ui.dp(c, 24)));
        scan.setOnClickListener(v -> actions.scan());
        final LayoutParams below = Ui.at(c, Ui.FILL, Ui.WRAP, 0, 0);
        below.bottomMargin = Ui.dp(c, 14);
        addView(scan, below);

        // Locked or not.
        hero = Ui.column(c);
        hero.setGravity(Gravity.CENTER);
        // As tall with the button as without, and low enough that the whole page fits (Tom, 2027-01-02).
        hero.setMinimumHeight(Ui.dp(c, 284));
        hero.setPadding(Ui.dp(c, 24), Ui.dp(c, 12), Ui.dp(c, 24), Ui.dp(c, 12));
        vault = new VaultView(c, this::paint);
        hero.addView(vault, new LayoutParams(Ui.dp(c, 150), Ui.dp(c, 132)));
        offline = Ui.icon(c, R.drawable.offline, Ui.WHITE);
        hero.addView(offline, new LayoutParams(Ui.dp(c, 104), Ui.dp(c, 104)));
        lockTitle = Ui.text(c, "", 38, Ui.WHITE, true);
        lockTitle.setGravity(Gravity.CENTER);
        hero.addView(lockTitle, Ui.at(c, Ui.WRAP, Ui.WRAP, 0, 2));
        lockText = Ui.text(c, "", 17, 0xE6FFFFFF, false);
        lockText.setGravity(Gravity.CENTER);
        hero.addView(lockText, Ui.at(c, Ui.WRAP, Ui.WRAP, 0, 2));
        lockPill = Ui.text(c, "Tap to lock", 18, c.getColor(R.color.bad), true);
        lockPill.setBackground(Ui.shape(c, Ui.WHITE, 27));
        lockPill.setPadding(Ui.dp(c, 30), Ui.dp(c, 11), Ui.dp(c, 30), Ui.dp(c, 11));
        hero.addView(lockPill, Ui.at(c, Ui.WRAP, Ui.WRAP, 0, PILL_GAP));
        hero.setOnClickListener(v -> actions.lock());
        hero.addOnLayoutChangeListener((v, l, t, r, b, l0, t0, r0, b0) -> glide());
        addView(hero);

        // ...or why the app can't know.
        trouble = Ui.card(c);
        trouble.setPadding(Ui.dp(c, 24), Ui.dp(c, 26), Ui.dp(c, 24), Ui.dp(c, 24));
        troubleIcon = Ui.disc(c, R.drawable.bluetooth, c.getColor(R.color.idle), 60);
        trouble.addView(troubleIcon);
        troubleTitle = Ui.text(c, "", 24, ink, true);
        trouble.addView(troubleTitle, Ui.at(c, Ui.FILL, Ui.WRAP, 0, 16));
        troubleText = Ui.text(c, "", 16, soft, false);
        trouble.addView(troubleText, Ui.at(c, Ui.FILL, Ui.WRAP, 0, 6));
        troubleButton = Ui.button(c, "", c.getColor(R.color.act), Ui.WHITE, v -> actions.fix(now.problem));
        trouble.addView(troubleButton, Ui.at(c, Ui.FILL, Ui.WRAP, 0, 20));
        addView(trouble);

        notice = Ui.text(c, "", 16, c.getColor(R.color.ink), true);
        notice.setBackground(Ui.shape(c, c.getColor(R.color.card), 24));
        notice.setPadding(Ui.dp(c, 20), Ui.dp(c, 16), Ui.dp(c, 20), Ui.dp(c, 16));
        addView(notice, Ui.at(c, Ui.FILL, Ui.WRAP, 0, 14));

        // Is this phone a key?
        key = Ui.row(c);
        key.setPadding(Ui.dp(c, 18), Ui.dp(c, 18), Ui.dp(c, 16), Ui.dp(c, 18));
        Ui.back(key, c.getColor(R.color.card), 24);
        keyIcon = Ui.disc(c, R.drawable.key, c.getColor(R.color.idle), 54);
        final int tight = Ui.dp(c, 9);
        keyIcon.setPadding(tight, tight, tight, tight);
        key.addView(keyIcon);
        final LinearLayout about = Ui.column(c);
        about.setPadding(Ui.dp(c, 16), 0, Ui.dp(c, 8), 0);
        keyTitle = Ui.text(c, "", 19, ink, true);
        about.addView(keyTitle);
        keyText = Ui.text(c, "", 15, soft, false);
        about.addView(keyText, Ui.at(c, Ui.FILL, Ui.WRAP, 0, 2));
        key.addView(about, new LayoutParams(0, Ui.WRAP, 1));
        key.addView(Ui.icon(c, R.drawable.next, soft), new LayoutParams(Ui.dp(c, 22), Ui.dp(c, 22)));
        key.setOnClickListener(v -> actions.key());
        addView(key, Ui.at(c, Ui.FILL, Ui.WRAP, 0, 14));

        // The rest.
        more = Ui.card(c);
        ask = light(c);
        askRow = entry(c, "Ask before unlocking", "The PIN then also needs your tap here", ask, v -> actions.ask(!now.ask));
        more.addView(askRow);
        askLine = divider(c);
        power = light(c);
        more.addView(entry(c, "Stay connected", "Also when the app is closed", power, v -> actions.power(!now.on)));
        divider(c);
        more.addView(entry(c, "How it works", null, Ui.icon(c, R.drawable.next, soft), v -> actions.help()));
        divider(c);
        more.addView(entry(c, "Details", "If something doesn't work", Ui.icon(c, R.drawable.next, soft), v -> actions.details()));
        addView(more, Ui.at(c, Ui.FILL, Ui.WRAP, 0, 14));
    }

    /** A switch that only shows: the whole row is tapped. */
    private static Switch light(Context c) {
        final Switch s = new Switch(c);
        s.setClickable(false);
        s.setFocusable(false);
        s.setBackground(null);
        return s;
    }

    private static void point(LinearLayout to, int icon, String title, String text) {
        final Context c = to.getContext();
        final LinearLayout row = Ui.row(c);
        row.setGravity(Gravity.TOP);
        row.addView(Ui.icon(c, icon, c.getColor(R.color.link)), new LayoutParams(Ui.dp(c, 28), Ui.dp(c, 28)));
        final LinearLayout words = Ui.column(c);
        words.setPadding(Ui.dp(c, 16), 0, 0, 0);
        words.addView(Ui.text(c, title, 17, c.getColor(R.color.ink), true));
        words.addView(Ui.text(c, text, 15, c.getColor(R.color.soft), false));
        row.addView(words, new LayoutParams(0, Ui.WRAP, 1));
        to.addView(row, Ui.at(c, Ui.FILL, Ui.WRAP, 0, 18));
    }

    private static LinearLayout entry(Context c, String title, String text, View end, OnClickListener tap) {
        final LinearLayout row = Ui.row(c);
        row.setMinimumHeight(Ui.dp(c, 58));
        row.setPadding(Ui.dp(c, 20), Ui.dp(c, 9), Ui.dp(c, 16), Ui.dp(c, 9));
        Ui.back(row, 0, 0);
        final LinearLayout words = Ui.column(c);
        words.addView(Ui.text(c, title, 17, c.getColor(R.color.ink), false));
        if (text != null) words.addView(Ui.text(c, text, 14, c.getColor(R.color.soft), false));
        row.addView(words, new LayoutParams(0, Ui.WRAP, 1));
        row.addView(end, end instanceof Switch ? new LayoutParams(Ui.WRAP, Ui.WRAP) : new LayoutParams(Ui.dp(c, 22), Ui.dp(c, 22)));
        row.setOnClickListener(tap);
        return row;
    }

    private View divider(Context c) {
        final View line = new View(c);
        line.setBackgroundColor(c.getColor(R.color.line));
        final LayoutParams at = new LayoutParams(Ui.FILL, Math.max(1, Ui.dp(c, 1)));
        at.setMarginStart(Ui.dp(c, 20));
        more.addView(line, at);
        return line;
    }

    private static void seen(View v, boolean yes) {
        v.setVisibility(yes ? VISIBLE : GONE);
    }

    private static void say(TextView t, String s) {
        if (!s.contentEquals(t.getText())) t.setText(s);  // TalkBack reads every change
    }

    void show(HomeState s) {
        final Context c = getContext();
        now = s;
        final int good = c.getColor(R.color.good), bad = c.getColor(R.color.bad), idle = c.getColor(R.color.idle);
        dot.setBackground(Ui.shape(c, s.on && s.live ? 0xFF2EAD56 : 0xFF8A95A0, 5));
        say(link, !s.on ? "Off" : s.live ? "Connected" : "Not connected");
        seen(welcome, !s.on);
        seen(more, s.on);
        seen(key, s.on && s.problem == HomeState.FINE);
        seen(scan, s.on && s.live && s.scan);
        seen(hero, s.on && s.problem == HomeState.FINE);
        seen(trouble, s.on && s.problem != HomeState.FINE);
        seen(notice, s.on && !s.notice.isEmpty());
        say(notice, s.notice);
        power.setChecked(s.on);
        ask.setChecked(s.ask);
        seen(askRow, s.key == HomeState.A_KEY);
        seen(askLine, s.key == HomeState.A_KEY);

        final boolean known = s.live && s.lock != HomeState.UNKNOWN, open = known && s.lock == HomeState.UNLOCKED;
        seen(vault, known);
        seen(offline, !known);
        if (known) vault.go(!open ? 1 : s.locking ? VaultView.SHUT : 0, moves);
        moves = known && hero.getVisibility() == VISIBLE && getWindowVisibility() == VISIBLE;
        paint();
        if (!known) say(lockText, (s.lock == HomeState.UNKNOWN ? "" : "Last seen " + (s.lock == HomeState.LOCKED ? "locked" : "unlocked") + ", " + s.since + "\n")
                + "It connects by itself when the Sticky is near");
        hero.setClickable(open && !s.locking);
        hero.setFocusable(open && !s.locking);

        keyIcon.setBackground(Ui.shape(c, !s.live || s.key == HomeState.UNKNOWN ? idle : s.key == HomeState.A_KEY ? good : bad, 27));
        if (s.key == HomeState.UNKNOWN) {
            say(keyTitle, "Phone key");
            say(keyText, "Shown when the Sticky is connected");
        } else if (!s.live) {
            say(keyTitle, "Phone key");
            say(keyText, s.key == HomeState.A_KEY ? "On when last connected" : "Off when last connected");
        } else if (s.key == HomeState.A_KEY) {
            say(keyTitle, "This phone is a key");
            say(keyText, "Your PIN needs it nearby");
        } else if (s.key == HomeState.KEY_LOST) {
            say(keyTitle, "Key deleted");
            say(keyText, "Tap to see what to do");
        } else {
            say(keyTitle, "Not a key yet");
            say(keyText, "Tap to make your Sticky safer");
        }

        if (s.problem == HomeState.BLUETOOTH_OFF) {
            trouble("Bluetooth is off", "Turn it on, and the app finds your Sticky by itself.", "Open Bluetooth settings");
        } else if (s.problem == HomeState.NOT_PAIRED) {
            trouble("Pair your Sticky", "On the Sticky, tap Connections, then Pair New Device. Then choose Sticky Vault in this "
                    + "phone's Bluetooth settings.", "Open Bluetooth settings");
        } else if (s.problem == HomeState.PAIR_AGAIN) {
            trouble("Pair your Sticky again", "The app can't talk to it. Update the Sticky if its software is old. Then forget "
                    + "Sticky Vault in this phone's Bluetooth settings and pair it again.", "Open Bluetooth settings");
        } else if (s.problem == HomeState.NO_PERMISSION) {
            trouble("Permission needed", "Without \"Nearby devices\" the app can't reach your Sticky. It isn't used for anything else.",
                    "Open app settings");
        }
    }

    /** The big card, which follows the door. Green only once the Sticky said it is locked; red at once when it opens. */
    private void paint() {
        final Context c = getContext();
        final boolean known = now.live && now.lock != HomeState.UNKNOWN, open = known && now.lock == HomeState.UNLOCKED;
        final float done = open ? 0 : VaultView.part(vault.at(), 0.84f, 1);
        final int color = known ? (int) new ArgbEvaluator().evaluate(done, c.getColor(R.color.bad), c.getColor(R.color.good))
                : c.getColor(R.color.idle);
        if (color != heroColor) Ui.back(hero, color, 32);
        heroColor = color;
        final boolean locking = open ? now.locking : done < 0.5f;
        say(lockTitle, !known ? "Not connected" : locking ? "Locking\u2026" : open ? "Unlocked" : "Locked");
        if (known) say(lockText, locking ? "" : "Since " + now.since);
        glide();
    }

    /** The button fades as the door closes, and the rest moves to the middle of the card, without a jump. */
    private void glide() {
        final boolean known = vault.getVisibility() == VISIBLE;
        final float gone = VaultView.part(vault.at(), 0, 0.2f);
        lockPill.setVisibility(!known ? GONE : gone < 1 ? VISIBLE : INVISIBLE);
        lockPill.setAlpha(1 - gone);
        final float down = known ? (lockPill.getHeight() + Ui.dp(getContext(), PILL_GAP)) / 2f * VaultView.part(vault.at(), 0.15f, VaultView.SHUT) : 0;
        vault.setTranslationY(down);
        lockTitle.setTranslationY(down);
        lockText.setTranslationY(down);
    }

    @Override
    protected void onWindowVisibilityChanged(int visibility) {
        super.onWindowVisibilityChanged(visibility);
        if (visibility != VISIBLE) moves = false;  // back later: show how it is, at once
    }

    private void trouble(String title, String text, String button) {
        say(troubleTitle, title);
        say(troubleText, text);
        say(troubleButton, button);
    }
}
