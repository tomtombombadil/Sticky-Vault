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

import java.text.SimpleDateFormat;
import java.util.ArrayDeque;
import java.util.Date;
import java.util.Locale;
import java.util.UUID;

/**
 * Keeps a Bluetooth link to the paired Sticky and sends back what it asks.
 *
 * A test (docs/SPEC.md, step 2): how fast and how reliably does a phone answer
 * with its screen off and the app closed? It holds no secret and unlocks nothing.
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
    static final ArrayDeque<String> history = new ArrayDeque<>();
    static Runnable onChange;

    private final Handler main = new Handler(Looper.getMainLooper());
    private BluetoothGatt gatt;
    private boolean sayingReady;  // the message on its way is "ready", not an answer
    private final BroadcastReceiver bluetoothChanged = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (BluetoothDevice.ACTION_BOND_STATE_CHANGED.equals(intent.getAction())) {
                if (gatt == null) connect();
                return;
            }
            final int now = intent.getIntExtra(BluetoothAdapter.EXTRA_STATE, BluetoothAdapter.ERROR);
            if (now == BluetoothAdapter.STATE_ON) connect();
            if (now == BluetoothAdapter.STATE_TURNING_OFF || now == BluetoothAdapter.STATE_OFF) {
                close();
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

    static void start(Context c) {
        c.startForegroundService(new Intent(c, LinkService.class));
    }

    @Override
    public void onCreate() {
        super.onCreate();
        getSystemService(NotificationManager.class).createNotificationChannel(
                new NotificationChannel(CHANNEL, "Connection to the Sticky", NotificationManager.IMPORTANCE_LOW));
        final IntentFilter filter = new IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED);
        filter.addAction(BluetoothDevice.ACTION_BOND_STATE_CHANGED);
        registerReceiver(bluetoothChanged, filter);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (Build.VERSION.SDK_INT >= 34) {
            startForeground(1, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE);
        } else {
            startForeground(1, notification());
        }
        if (gatt == null) connect();
        return START_STICKY;
    }

    @Override
    public void onDestroy() {
        unregisterReceiver(bluetoothChanged);
        close();
        main.removeCallbacksAndMessages(null);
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
        return new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.status)
                .setContentTitle("Sticky Vault Test")
                .setContentText(state)
                .setContentIntent(open)
                .setOngoing(true)
                .build();
    }

    private void connect() {
        close();
        if (!allowed(this)) {
            say("Needs permission to use Bluetooth");
            return;
        }
        final BluetoothAdapter adapter = getSystemService(BluetoothManager.class).getAdapter();
        if (adapter == null || !adapter.isEnabled()) {
            say("Bluetooth is off");
            return;
        }
        for (BluetoothDevice device : adapter.getBondedDevices()) {
            if (!STICKY_NAME.equals(device.getName())) continue;
            say("Waiting for the Sticky");
            // autoConnect: Android itself watches for it, also with the screen off.
            gatt = device.connectGatt(this, true, callback, BluetoothDevice.TRANSPORT_LE);
            return;
        }
        say("Not paired yet: pair the Sticky in Android's Bluetooth settings first");
    }

    private void close() {
        if (gatt != null) {
            gatt.close();
            gatt = null;
        }
    }

    private void say(String what) {
        main.post(() -> {
            if (what.equals(state)) return;
            state = what;
            note(what);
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

    private final BluetoothGattCallback callback = new BluetoothGattCallback() {
        @Override
        public void onConnectionStateChange(BluetoothGatt g, int status, int now) {
            if (now == BluetoothProfile.STATE_CONNECTED) {
                say("Connected, setting up");
                g.discoverServices();
            } else if (now == BluetoothProfile.STATE_DISCONNECTED) {
                say("Waiting for the Sticky");
                // A new wait each time: one that failed may not resume by itself.
                main.postDelayed(() -> {
                    if (g == gatt) connect();
                }, 200);
            }
        }

        @Override
        public void onServicesDiscovered(BluetoothGatt g, int status) {
            final BluetoothGattService service = g.getService(SERVICE);
            final BluetoothGattCharacteristic ask = service == null ? null : service.getCharacteristic(ASK);
            final BluetoothGattDescriptor cccd = ask == null ? null : ask.getDescriptor(CCCD);
            if (cccd == null) {
                say("This Sticky has no test version (" + status + "). If it has: forget it here and pair again");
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
            main.post(() -> {
                sayingReady = true;
                send(g, d.getCharacteristic().getService().getCharacteristic(ANSWER), new byte[] {1}, 0);
            });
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
            final BluetoothGattCharacteristic back = c.getService().getCharacteristic(ANSWER);
            main.post(() -> send(g, back, value, 0));
        }

        /** Android takes one message at a time: busy with the one before, try again shortly. */
        private void send(BluetoothGatt g, BluetoothGattCharacteristic to, byte[] value, int tries) {
            if (g != gatt || to == null) return;
            to.setWriteType(BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);
            to.setValue(value);
            if (g.writeCharacteristic(to)) return;
            if (tries < 100) main.postDelayed(() -> send(g, to, value, tries + 1), 20);
            else note("Android did not send the answer");
        }

        @Override
        public void onCharacteristicWrite(BluetoothGatt g, BluetoothGattCharacteristic c, int status) {
            main.post(() -> {
                if (sayingReady) {
                    sayingReady = false;
                    if (status != BluetoothGatt.GATT_SUCCESS) note("Saying ready failed (" + status + ")");
                    return;
                }
                if (status == BluetoothGatt.GATT_SUCCESS) answers++;
                note(status == BluetoothGatt.GATT_SUCCESS ? "Answered the Sticky" : "Answer failed (" + status + ")");
            });
        }
    };
}
