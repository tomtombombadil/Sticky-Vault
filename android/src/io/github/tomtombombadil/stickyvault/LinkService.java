package io.github.tomtombombadil.stickyvault;

import android.Manifest;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import android.widget.Toast;

import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.Date;
import java.util.Locale;
import java.util.UUID;

/**
 * Keeps a Bluetooth link to the paired Sticky and sends back what it asks.
 *
 * It shows whether the Sticky is locked, can lock it, and can be half of its key (PhoneKey):
 * the Sticky asks for that only after its owner typed the PIN there.
 */
@SuppressWarnings("deprecation")  // the older GATT calls also work on Android 10 to 12
public final class LinkService extends Service {
    private static final UUID SERVICE = UUID.fromString("5f7a0001-6c1e-4b0e-9a55-537469636b79");
    private static final UUID ASK = UUID.fromString("5f7a0002-6c1e-4b0e-9a55-537469636b79");
    private static final UUID ANSWER = UUID.fromString("5f7a0003-6c1e-4b0e-9a55-537469636b79");
    private static final UUID CCCD = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");
    private static final String STICKY_NAME = "Sticky Vault";
    private static final String CHANNEL = "link";

    /** What the app's page shows. Read and changed on the main thread only. */
    static String state = "Off";
    static int answers;
    static String lockResult = "";  // only a Lock tap that failed
    private static final byte STATUS = 0x10;
    private static final byte KEY_STATUS = 0x11;
    private static final int UNKNOWN = -1, UNLOCKED = 0, LOCKED = 1;
    private static int lockState = UNKNOWN;  // what the Sticky said last...
    private static String lockSince = "";    // ...and when
    private static boolean live;             // it is connected, so that is how it is now
    // Is this phone half of the key? The Sticky must have it on its list AND the key must still be
    // in this phone: uninstalling the app deletes it (Tom was shown green without one, 2027-01-01).
    private static final int NOT_A_KEY = 0, A_KEY = 1, KEY_LOST = 2;
    private static int keyState = UNKNOWN;
    static int signal;                       // dBm, 0 = not measured

    private static boolean locking;          // asked, and the Sticky hasn't said it did
    private static int problem = HomeState.FINE;

    static HomeState home(Context c) {
        final HomeState s = new HomeState();
        s.on = isOn(c);
        s.live = live && lockState != UNKNOWN;
        s.lock = lockState;
        s.since = lockSince;
        s.locking = locking;
        s.notice = lockResult;
        s.key = keyState;
        s.ask = asksFirst(c);
        s.scan = scanWanted();
        s.problem = allowed(c) ? problem : HomeState.NO_PERMISSION;
        return s;
    }

    // A scanned 2FA code: see SCAN_WANTED in components/ble/ble_keyboard.c.
    private static final byte SCAN_WANTED = 0x12, SCAN_RESULT = 0x13, SCAN_PART = 0x30;
    private static boolean scanWanted;

    /** The Sticky waits for a code: the only time it takes one. */
    static boolean scanWanted() {
        return live && scanWanted;
    }

    /** Told once how it ended. Set by the camera page while it shows. */
    interface ScanEnd {
        void ended(boolean added, String text);
    }

    static ScanEnd scanEnd;

    static void sendScan(String code) {
        if (running != null) running.scan(code);
        else if (scanEnd != null) scanEnd.ended(false, "The app is off. Turn it on first.");
    }

    /** The owner is done scanning. The Sticky stops waiting and says so, which takes the card away. */
    static void leaveScan() {
        if (running == null || !scanWanted() || !running.ready || running.gatt == null) return;
        final BluetoothGattService service = running.gatt.getService(SERVICE);
        if (service == null) return;
        running.callback.send(running.gatt, service.getCharacteristic(ANSWER), new byte[] {4}, SCAN_LEFT, 0);
    }

    private void scanEnded(boolean added, String text) {
        note(text);
        if (scanEnd != null) scanEnd.ended(added, text);
        else Toast.makeText(this, text, Toast.LENGTH_LONG).show();
    }

    private static LinkService running;

    /** While the page is open: how strong the Sticky's signal is here. */
    static void measure() {
        if (running != null && running.ready && running.gatt != null) running.gatt.readRemoteRssi();
        else signal = 0;
    }
    static final ArrayDeque<String> history = new ArrayDeque<>();
    static Runnable onChange;

    private final Handler main = new Handler(Looper.getMainLooper());
    private BluetoothGatt gatt;
    private BluetoothDevice sticky;
    private boolean waits;  // gatt is one Android reconnects by itself
    private boolean up;     // Android told us the Sticky is connected
    private boolean ready;  // ...and the app can answer
    private static final int ANSWERING = 0, READY = 1, LOCK = 2;  // READY and LOCK: also what is sent
    private static final int KEY = 4, SCAN = 5, SCAN_LEFT = 6, ASKING = 7;
    private byte[] scan;   // what is being sent; wiped after
    private int scanSent, scanPart;
    // The Phone Key's messages: see KEY_ASK in components/ble/ble_keyboard.c.
    private static final byte KEY_ASK = 0x20, KEY_ANSWER = 0x21, KEY_ASK_MAKE = 0x23, NO_KEY = 3;
    private static final byte KEY_OVER = 0x24, OWNER_ASKED = 6, OWNER_SAID_NO = 7;
    private static final String DO_LOCK = "lock", DO_YES = "yes", DO_NO = "no";
    private int sending = ANSWERING;  // what the message on its way is
    private final BroadcastReceiver bluetoothChanged = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (BluetoothDevice.ACTION_ACL_CONNECTED.equals(intent.getAction())) {
                checkSoon();
                return;
            }
            if (BluetoothDevice.ACTION_BOND_STATE_CHANGED.equals(intent.getAction())) {
                // Paired again: what Android knew about the Sticky before is void.
                if (!up) connect(true);
                return;
            }
            final int now = intent.getIntExtra(BluetoothAdapter.EXTRA_STATE, BluetoothAdapter.ERROR);
            if (now == BluetoothAdapter.STATE_ON) connect(true);
            if (now == BluetoothAdapter.STATE_TURNING_OFF || now == BluetoothAdapter.STATE_OFF) {
                close();
                problem = HomeState.BLUETOOTH_OFF;
                say("Bluetooth is off");
            }
        }
    };

    static boolean allowed(Context c) {
        return Build.VERSION.SDK_INT < 31
                || c.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED;
    }

    static boolean isOn(Context c) {
        return c.getSharedPreferences("settings", MODE_PRIVATE).getBoolean("on", false);
    }

    static void setOn(Context c, boolean on) {
        c.getSharedPreferences("settings", MODE_PRIVATE).edit().putBoolean("on", on).apply();
    }

    // "Ask before unlocking" (UnlockAsk): off unless the owner turns it on.
    private static final String ASKS = "unlock";  // the notification that pops up
    private static final UnlockAsk ask = new UnlockAsk();
    static Runnable askEnd;  // closes the page with the question

    static boolean asksFirst(Context c) {
        return c.getSharedPreferences("settings", MODE_PRIVATE).getBoolean("ask", false);
    }

    static void setAsksFirst(Context c, boolean on) {
        c.getSharedPreferences("settings", MODE_PRIVATE).edit().putBoolean("ask", on).apply();
    }

    /** Can the question appear while the app is closed? */
    static boolean canPopUp(Context c) {
        final NotificationManager to = c.getSystemService(NotificationManager.class);
        final NotificationChannel channel = to.getNotificationChannel(ASKS);
        return to.areNotificationsEnabled() && (channel == null || channel.getImportance() >= NotificationManager.IMPORTANCE_HIGH);
    }

    static boolean askWaits() {
        return ask.waits(SystemClock.elapsedRealtime());
    }

    /** The owner's tap. */
    static void reply(boolean yes) {
        if (running != null) running.replied(yes);
    }

    private void replied(boolean yes) {
        final byte[] question = ask.yes(SystemClock.elapsedRealtime());
        if (!yes) ask.forget();
        hideAsk();
        final BluetoothGattService service = ready && gatt != null ? gatt.getService(SERVICE) : null;
        if (question == null || service == null) {
            note("The Sticky stopped waiting for your tap");
            Toast.makeText(this, "The Sticky stopped waiting. Type the PIN again.", Toast.LENGTH_LONG).show();
            return;
        }
        final BluetoothGattCharacteristic back = service.getCharacteristic(ANSWER);
        note(yes ? "You said yes: unlock" : "You said no: don't unlock");
        if (yes) callback.half(gatt, back, question);
        else callback.send(gatt, back, new byte[] {OWNER_SAID_NO}, ASKING, 0);
    }

    private final Runnable askLate = this::endAsk;

    private void endAsk() {
        ask.over();
        hideAsk();
    }

    private void hideAsk() {
        main.removeCallbacks(askLate);
        getSystemService(NotificationManager.class).cancel(2);
        if (askEnd != null) askEnd.run();
    }

    private void showAsk() {
        note("The Sticky wants to unlock: asking you");
        main.removeCallbacks(askLate);
        main.postDelayed(askLate, UnlockAsk.LIMIT);
        final Intent page = new Intent(this, AskActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        if (onChange != null) {  // the app is on the screen
            startActivity(page);
            return;
        }
        if (!canPopUp(this)) note("Android doesn't let the question pop up: see the app's notification settings");
        final Notification.Builder builder = new Notification.Builder(this, ASKS)
                .setSmallIcon(R.drawable.status)
                .setContentTitle("Unlock your Sticky?")
                .setContentText("Someone is using its keypad. Is that you?")
                .setColor(getColor(R.color.act))
                .setContentIntent(PendingIntent.getActivity(this, 2, page, PendingIntent.FLAG_IMMUTABLE))
                .setLocalOnly(true)  // not from a watch
                .setTimeoutAfter(UnlockAsk.LIMIT);
        // Older Androids can't ask for the phone's own lock first. There the page is the way: it does.
        if (Build.VERSION.SDK_INT >= 31) builder.addAction(action("Unlock", DO_YES, 3));
        builder.addAction(action("No", DO_NO, 4));
        getSystemService(NotificationManager.class).notify(2, builder.build());
    }

    private Notification.Action action(String name, String what, int id) {
        final Notification.Action.Builder b = new Notification.Action.Builder(null, name, PendingIntent.getForegroundService(
                this, id, new Intent(this, LinkService.class).setAction(what), PendingIntent.FLAG_IMMUTABLE));
        if (Build.VERSION.SDK_INT >= 31 && what.equals(DO_YES)) b.setAuthenticationRequired(true);
        return b.build();
    }

    static void start(Context c) {
        c.startForegroundService(new Intent(c, LinkService.class));
    }

    /** Asks the Sticky to lock. */
    static Intent lockIntent(Context c) {
        return new Intent(c, LinkService.class).setAction(DO_LOCK);
    }

    @Override
    public void onCreate() {
        super.onCreate();
        running = this;
        getSystemService(NotificationManager.class).createNotificationChannel(
                new NotificationChannel(CHANNEL, "Connection to the Sticky", NotificationManager.IMPORTANCE_LOW));
        getSystemService(NotificationManager.class).deleteNotificationChannel("asks");  // left by app 1.5
        getSystemService(NotificationManager.class).createNotificationChannel(
                new NotificationChannel(ASKS, "Ask before unlocking", NotificationManager.IMPORTANCE_HIGH));
        final IntentFilter filter = new IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED);
        filter.addAction(BluetoothDevice.ACTION_BOND_STATE_CHANGED);
        filter.addAction(BluetoothDevice.ACTION_ACL_CONNECTED);
        registerReceiver(bluetoothChanged, filter);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (Build.VERSION.SDK_INT >= 34) {
            startForeground(1, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE);
        } else {
            startForeground(1, notification());
        }
        if (gatt == null) connect(true);
        else checkSoon();
        if (intent != null && DO_LOCK.equals(intent.getAction())) lock();
        if (intent != null && DO_YES.equals(intent.getAction())) replied(true);
        if (intent != null && DO_NO.equals(intent.getAction())) replied(false);
        return START_STICKY;
    }

    private void lock() {
        if (live && lockState == LOCKED) return;  // nothing to do
        final BluetoothGattService service = ready && gatt != null ? gatt.getService(SERVICE) : null;
        final BluetoothGattCharacteristic to = service == null ? null : service.getCharacteristic(ANSWER);
        if (to == null) tell("Not locked: the Sticky is out of reach.");
        else {
            locking = true;
            changed();
            main.removeCallbacks(unsure);
            main.postDelayed(unsure, 6000);
            callback.send(gatt, to, new byte[] {LOCK}, LOCK, 0);
        }
    }

    private final Runnable unsure = () -> {
        if (locking) tell("The Sticky didn't confirm it. Look whether it's locked.");
    };

    private void scan(String code) {
        final byte[] bytes = code.getBytes(StandardCharsets.UTF_8);
        if (!scanWanted() || gatt == null || !ready) scanEnded(false, "The Sticky isn't waiting for a code. Tap 2FA Codes, then Add Code on it.");
        else if (bytes.length > 511) scanEnded(false, "That code is too long for the Sticky.");
        else {
            scan = bytes;
            scanSent = 0;
            nextScanPart();
        }
    }

    private void nextScanPart() {
        final BluetoothGattService service = ready && gatt != null ? gatt.getService(SERVICE) : null;
        final BluetoothGattCharacteristic to = service == null ? null : service.getCharacteristic(ANSWER);
        if (to == null) {
            endScan("The connection to the Sticky was lost. Come closer and try again.");
            return;
        }
        // 20 bytes fit every link. 16 and 17 bytes mean something else to the Sticky.
        scanPart = Math.min(15, scan.length - scanSent);
        if (scanPart == 11 || scanPart == 12) scanPart = 10;
        final byte[] part = new byte[5 + scanPart];
        part[0] = SCAN_PART;
        part[1] = (byte) scanSent;
        part[2] = (byte) (scanSent >> 8);
        part[3] = (byte) scan.length;
        part[4] = (byte) (scan.length >> 8);
        System.arraycopy(scan, scanSent, part, 5, scanPart);
        callback.send(gatt, to, part, SCAN, 0);
    }

    private void endScan(String problem) {
        if (scan != null) Arrays.fill(scan, (byte) 0);
        scan = null;
        if (problem != null) scanEnded(false, problem);
    }

    /** Also over whatever the phone shows: the notification's button has no page of its own. */
    private void tell(String what) {
        note(what);
        locking = false;
        lockResult = what;
        getSystemService(NotificationManager.class).notify(1, notification());
        Toast.makeText(this, what, Toast.LENGTH_LONG).show();
        changed();
    }

    @Override
    public void onDestroy() {
        unregisterReceiver(bluetoothChanged);
        close();
        main.removeCallbacksAndMessages(null);
        running = null;
        state = "Off";
        changed();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    private Notification notification() {
        final PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class),
                PendingIntent.FLAG_IMMUTABLE);
        final Notification.Builder builder = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.status)
                .setContentTitle(!live || lockState == UNKNOWN ? "Sticky not connected" : lockState == LOCKED ? "Sticky is locked" : "Sticky is unlocked")
                .setContentText(!lockResult.isEmpty() ? lockResult
                        : lockState == UNKNOWN ? "It connects by itself when it's near"
                        : live ? "Since " + lockSince : "Last seen " + (lockState == LOCKED ? "locked" : "unlocked") + ", " + lockSince)
                .setShowWhen(false)
                .setColor(getColor(!live || lockState == UNKNOWN ? R.color.idle : lockState == LOCKED ? R.color.good : R.color.bad))
                .setContentIntent(open)
                .setOngoing(true);
        if (live && lockState == UNLOCKED) {
            builder.addAction(new Notification.Action.Builder(null, "Lock", PendingIntent.getForegroundService(
                    this, 1, lockIntent(this), PendingIntent.FLAG_IMMUTABLE)).build());
        }
        return builder.build();
    }

    /** wait: Android watches for the Sticky, also with the screen off. Else: now. */
    private void connect(boolean wait) {
        close();
        if (!allowed(this)) {
            problem = HomeState.NO_PERMISSION;
            say("Needs permission to use Bluetooth");
            return;
        }
        final BluetoothAdapter adapter = getSystemService(BluetoothManager.class).getAdapter();
        if (adapter == null || !adapter.isEnabled()) {
            problem = HomeState.BLUETOOTH_OFF;
            say("Bluetooth is off");
            return;
        }
        for (BluetoothDevice device : adapter.getBondedDevices()) {
            if (!STICKY_NAME.equals(device.getName())) continue;
            if (problem != HomeState.PAIR_AGAIN) problem = HomeState.FINE;
            say("Waiting for the Sticky");
            sticky = device;
            waits = wait;
            gatt = device.connectGatt(this, wait, callback, BluetoothDevice.TRANSPORT_LE,
                    BluetoothDevice.PHY_LE_1M_MASK, main);
            checkSoon();
            return;
        }
        problem = HomeState.NOT_PAIRED;
        say("Not paired yet: pair the Sticky in Android's Bluetooth settings first");
    }

    private void close() {
        if (gatt != null) {
            gatt.close();
            gatt = null;
        }
        up = false;
        ready = false;
        live = false;
        locking = false;
        scanWanted = false;
        ask.forget();
        hideAsk();
        endScan(null);
        sending = ANSWERING;
        main.removeCallbacks(check);
    }

    private void checkSoon() {
        main.removeCallbacks(check);
        main.postDelayed(check, 2000);
    }

    /**
     * Android uses the Sticky as a keyboard too. When that side connects first, Android may
     * not tell the app, so the app looks for itself. Also starts a stuck set-up over.
     */
    private final Runnable check = () -> {
        if (ready || sticky == null || !allowed(this)) return;
        final boolean here = getSystemService(BluetoothManager.class)
                .getConnectionState(sticky, BluetoothProfile.GATT) == BluetoothProfile.STATE_CONNECTED;
        if (!here) return;
        note(up ? "Set-up got stuck: again" : "Connected without a word from Android: joining");
        connect(false);
    };

    private void say(String what) {
        main.post(() -> {
            if (!what.equals(state)) {
                state = what;
                note(what);
            }
            getSystemService(NotificationManager.class).notify(1, notification());
        });
    }

    private static void note(String what) {
        history.addFirst(new SimpleDateFormat("HH:mm:ss", Locale.US).format(new Date()) + "  " + what);
        while (history.size() > 200) history.removeLast();
        changed();
    }

    private static void changed() {
        if (onChange != null) onChange.run();
    }

    private final Callback callback = new Callback();

    private final class Callback extends BluetoothGattCallback {
        @Override
        public void onConnectionStateChange(BluetoothGatt g, int status, int now) {
            if (g != gatt) return;
            if (now == BluetoothProfile.STATE_CONNECTED) {
                up = true;
                say("Connected, setting up");
                main.removeCallbacks(check);
                main.postDelayed(check, 10000);
                g.discoverServices();
            } else if (now == BluetoothProfile.STATE_DISCONNECTED) {
                up = false;
                ready = false;
                live = false;
                scanWanted = false;
                ask.forget();
                hideAsk();
                if (scan != null) endScan("The connection to the Sticky was lost. Come closer and try again.");
                if (sending == LOCK) tell("The connection broke. Look whether the Sticky locked.");
                sending = ANSWERING;
                say("Waiting for the Sticky");
                // Android goes on waiting by itself, unless this one was for now only.
                if (!waits) connect(true);
                else checkSoon();
            }
        }

        @Override
        public void onServicesDiscovered(BluetoothGatt g, int status) {
            final BluetoothGattService service = g.getService(SERVICE);
            final BluetoothGattCharacteristic ask = service == null ? null : service.getCharacteristic(ASK);
            final BluetoothGattDescriptor cccd = ask == null ? null : ask.getDescriptor(CCCD);
            if (cccd == null) {
                problem = HomeState.PAIR_AGAIN;
                say("The Sticky doesn't know this app (" + status + ")");
                return;
            }
            g.setCharacteristicNotification(ask, true);
            cccd.setValue(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
            g.writeDescriptor(cccd);
        }

        @Override
        public void onDescriptorWrite(BluetoothGatt g, BluetoothGattDescriptor d, int status) {
            say(status == BluetoothGatt.GATT_SUCCESS ? "Connected" : "Set-up failed (" + status + ")");
            if (status != BluetoothGatt.GATT_SUCCESS) return;
            ready = true;
            problem = HomeState.FINE;
            main.post(() -> send(g, d.getCharacteristic().getService().getCharacteristic(ANSWER),
                    new byte[] {READY}, READY, 0));
        }

        // Android 12 and older.
        @Override
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c) {
            if (Build.VERSION.SDK_INT < 33) answer(g, c, c.getValue());
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c, byte[] value) {
            answer(g, c, value);
        }

        private void answer(BluetoothGatt g, BluetoothGattCharacteristic c, byte[] value) {
            if (!ASK.equals(c.getUuid())) return;
            if (value.length == 2 && value[0] == STATUS) {
                main.post(() -> status(g, value[1] == 1 ? LOCKED : UNLOCKED));
                return;
            }
            if (value.length == 2 && value[0] == KEY_STATUS) {
                keyStatus(g, value[1] == 1);
                return;
            }
            if (value.length == 2 && value[0] == SCAN_WANTED) {
                main.post(() -> {
                    if (g != gatt) return;
                    scanWanted = value[1] == 1;
                    if (scanWanted) note("The Sticky waits for a 2FA code");
                    changed();
                });
                return;
            }
            if (value.length == 2 && value[0] == SCAN_RESULT) {
                main.post(() -> {
                    if (g != gatt) return;
                    scanEnded(value[1] == 0, value[1] == 0 ? "It's on your Sticky now, ready to use."
                            : value[1] == 1 ? "The Sticky already has this code."
                            : value[1] == 2 ? "The Sticky can't use this kind of code."
                            : "The Sticky could not save the code on its memory card.");
                });
                return;
            }
            if (value.length == 2 && value[0] == KEY_OVER) {
                main.post(() -> {
                    if (g == gatt) endAsk();
                });
                return;
            }
            final BluetoothGattCharacteristic back = c.getService().getCharacteristic(ANSWER);
            if (value.length == 17) {
                if (value[0] != KEY_ASK && value[0] != KEY_ASK_MAKE) return;
                if (asksFirst(LinkService.this)) first(g, back, value);
                else half(g, back, value);
                return;
            }
            main.post(() -> send(g, back, value, ANSWERING, 0));
        }

        /** The Sticky said if this phone is on its list; the phone's key store says if the key is here. */
        private void keyStatus(BluetoothGatt g, boolean listed) {
            new Thread(() -> {
                int found = NOT_A_KEY;
                String problem = null;
                if (listed) {
                    try {
                        found = PhoneKey.exists() ? A_KEY : KEY_LOST;
                    } catch (Exception e) {
                        found = UNKNOWN;
                        problem = "The phone's key store failed: " + e.getClass().getSimpleName();
                    }
                }
                final int now = found;
                final String bad = problem;
                main.post(() -> {
                    if (g != gatt) return;
                    if (bad != null) note(bad);
                    else if (now != keyState) {
                        note(now == A_KEY ? "This phone is a key to the Sticky"
                                : now == KEY_LOST ? "The Sticky expects a key this phone no longer has"
                                : "This phone is not a key to the Sticky");
                    }
                    keyState = now;
                    changed();
                });
            }).start();
        }

        /** Asks the owner, unless there is no key to give. */
        private void first(BluetoothGatt g, BluetoothGattCharacteristic back, byte[] question) {
            new Thread(() -> {
                boolean none;
                try {
                    none = !PhoneKey.exists();
                } catch (Exception e) {
                    none = false;
                }
                final boolean nothing = none;
                main.post(() -> {
                    if (g != gatt) return;
                    final int what = nothing ? UnlockAsk.ANSWER : ask.asked(question, SystemClock.elapsedRealtime());
                    if (what == UnlockAsk.ANSWER) {
                        half(g, back, question);
                        return;
                    }
                    send(g, back, new byte[] {OWNER_ASKED}, ASKING, 0);
                    if (what == UnlockAsk.NEW) showAsk();
                });
            }).start();
        }

        /** The security chip may take a moment: not on the main thread. */
        private void half(BluetoothGatt g, BluetoothGattCharacteristic back, byte[] question) {
            new Thread(() -> {
                byte[] message;
                String problem = null;
                try {
                    final byte[] answer = PhoneKey.answer(Arrays.copyOfRange(question, 1, 17), question[0] == KEY_ASK_MAKE);
                    if (answer == null) {
                        message = new byte[] {NO_KEY};
                        problem = "The Sticky asked for a key this phone doesn't have";
                    } else {
                        message = new byte[17];
                        message[0] = KEY_ANSWER;
                        System.arraycopy(answer, 0, message, 1, 16);
                    }
                } catch (Exception e) {
                    message = null;
                    problem = "The phone's key store failed: " + e.getClass().getSimpleName();
                }
                final byte[] out = message;
                final String bad = problem;
                main.post(() -> {
                    if (bad != null) note(bad);
                    if (out != null) send(g, back, out, out.length == 1 ? ANSWERING : KEY, 0);
                });
            }).start();
        }

        private void status(BluetoothGatt g, int now) {
            if (g != gatt) return;
            final boolean news = now != lockState;
            live = true;
            lockState = now;
            lockResult = "";
            locking = false;
            if (news) {
                lockSince = android.text.format.DateFormat.getTimeFormat(LinkService.this).format(new Date());
                note(now == LOCKED ? "The Sticky is locked" : "The Sticky is unlocked");
            }
            getSystemService(NotificationManager.class).notify(1, notification());
            changed();
        }

        @Override
        public void onReadRemoteRssi(BluetoothGatt g, int rssi, int status) {
            main.post(() -> {
                if (g != gatt || status != BluetoothGatt.GATT_SUCCESS) return;
                signal = rssi;
                changed();
            });
        }

        /** Android takes one message at a time: busy with the one before, try again shortly. */
        void send(BluetoothGatt g, BluetoothGattCharacteristic to, byte[] value, int what, int tries) {
            if (g != gatt || to == null) {
                if (what == LOCK) tell("Not locked: the connection to the Sticky broke.");
                if (what == SCAN) endScan("The connection to the Sticky was lost. Come closer and try again.");
                return;
            }
            to.setWriteType(BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);
            to.setValue(value);
            if (g.writeCharacteristic(to)) {
                sending = what;
                return;
            }
            if (tries < 100) main.postDelayed(() -> send(g, to, value, what, tries + 1), 20);
            else if (what == LOCK) tell("Not locked: Android didn't send it. Try again.");
            else if (what == SCAN) endScan("Android did not send the code. Try again.");
            else note("Android did not send the answer");
        }

        @Override
        public void onCharacteristicWrite(BluetoothGatt g, BluetoothGattCharacteristic c, int status) {
            main.post(() -> {
                final int what = sending;
                sending = ANSWERING;
                if (what == LOCK) {
                    // That it is locked now, the Sticky says itself (status).
                    if (status != BluetoothGatt.GATT_SUCCESS) tell("Not locked: the Sticky refused (" + status + ").");
                    return;
                }
                if (what == SCAN) {
                    if (scan == null) return;
                    if (status != BluetoothGatt.GATT_SUCCESS) {
                        endScan("The Sticky stopped waiting for a code. Tap Add Code on it and try again.");
                        return;
                    }
                    scanSent += scanPart;
                    if (scanSent < scan.length) nextScanPart();
                    else endScan(null);  // what became of it, the Sticky says (SCAN_RESULT)
                    return;
                }
                if (what == KEY) {
                    note(status == BluetoothGatt.GATT_SUCCESS ? "Gave the Sticky this phone's half of the key"
                            : "The Sticky didn't take the key (" + status + ")");
                    return;
                }
                if (what == ASKING) {
                    if (status != BluetoothGatt.GATT_SUCCESS) note("The Sticky doesn't wait for your tap: it needs version 0.33.0");
                    return;
                }
                if (what == SCAN_LEFT) {
                    if (status != BluetoothGatt.GATT_SUCCESS) note("The Sticky didn't take the end of the scan (" + status + ")");
                    return;
                }
                if (what == READY) {
                    if (status != BluetoothGatt.GATT_SUCCESS) note("Saying ready failed (" + status + ")");
                    return;
                }
                if (status == BluetoothGatt.GATT_SUCCESS) answers++;
                note(status == BluetoothGatt.GATT_SUCCESS ? "Answered the Sticky" : "Answer failed (" + status + ")");
            });
        }
    }
}
