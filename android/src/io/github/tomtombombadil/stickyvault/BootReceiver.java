package io.github.tomtombombadil.stickyvault;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/** Answers the Sticky again after the phone restarted or the app was updated. */
public final class BootReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        if (LinkService.isOn(context) && LinkService.allowed(context)) LinkService.start(context);
    }
}
