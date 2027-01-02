package io.github.tomtombombadil.stickyvault;

import android.app.Activity;
import android.os.Bundle;
import android.view.Gravity;
import android.widget.LinearLayout;
import android.widget.TextView;

/** "Unlock your Sticky?", if the owner wants to be asked. Android shows it only on an unlocked phone. */
public final class AskActivity extends Activity {
    static boolean demo;  // screenshots

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        final int ink = getColor(R.color.ink);
        final LinearLayout page = Ui.column(this);
        page.setGravity(Gravity.CENTER_HORIZONTAL);
        page.addView(Ui.disc(this, R.drawable.key, getColor(R.color.act), 96), Ui.at(this, Ui.dp(this, 96), Ui.dp(this, 96), 0, 48));
        final TextView title = Ui.text(this, "Unlock your Sticky?", 28, ink, true);
        title.setGravity(Gravity.CENTER);
        page.addView(title, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 22));
        final TextView text = Ui.text(this, "Someone is using its keypad. Is that you?", 17, getColor(R.color.soft), false);
        text.setGravity(Gravity.CENTER);
        page.addView(text, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 8));
        final TextView yes = Ui.button(this, "Unlock", getColor(R.color.act), Ui.WHITE, v -> reply(true));
        yes.setFilterTouchesWhenObscured(true);  // no other app may draw over it
        page.addView(yes, Ui.at(this, Ui.FILL, Ui.WRAP, 0, 32));
        page.addView(Ui.button(this, "No", getColor(R.color.line), ink, v -> reply(false)), Ui.at(this, Ui.FILL, Ui.WRAP, 0, 12));
        Ui.page(this, page);
    }

    private void reply(boolean yes) {
        LinkService.reply(yes);
        finish();
    }

    @Override
    protected void onResume() {
        super.onResume();
        LinkService.askEnd = this::finish;
        if (!LinkService.askWaits() && !demo) finish();
    }

    @Override
    protected void onPause() {
        LinkService.askEnd = null;
        super.onPause();
    }
}
