package io.github.tomtombombadil.stickyvault;

import android.Manifest;
import android.app.Activity;
import android.content.pm.PackageManager;
import android.graphics.ImageFormat;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.media.Image;
import android.media.ImageReader;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.view.Gravity;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowManager;
import android.widget.FrameLayout;

import com.google.zxing.BinaryBitmap;
import com.google.zxing.PlanarYUVLuminanceSource;
import com.google.zxing.ReaderException;
import com.google.zxing.common.HybridBinarizer;
import com.google.zxing.qrcode.QRCodeReader;

import java.nio.ByteBuffer;
import java.util.Arrays;
import java.util.Locale;

/**
 * The camera: finds a website's 2FA QR code and hands its text to the Sticky. No picture and
 * no code is kept on the phone, and the page can't be captured in a screenshot.
 */
public final class ScanActivity extends Activity implements SurfaceHolder.Callback {
    private static final int WIDTH = 1280, HEIGHT = 720;  // every camera has it
    private ScanLook text;
    private SurfaceHolder preview;
    private HandlerThread thread;
    private Handler work;
    private CameraDevice camera;
    private ImageReader images;
    private volatile boolean done;
    private boolean sending;  // the Sticky has the code and hasn't said what became of it
    private FrameLayout page;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Runnable late = () -> ended(false, "The Sticky didn't answer. Look at its screen.");

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        page = new FrameLayout(this);
        page.setBackgroundColor(0xFF000000);
        final SurfaceView view = new SurfaceView(this);
        // The page is upright, the camera's picture lies on its side: 9 wide, 16 high.
        final int width = getResources().getDisplayMetrics().widthPixels;
        page.addView(view, new FrameLayout.LayoutParams(width, width * WIDTH / HEIGHT, Gravity.CENTER));
        text = new ScanLook(this, v -> finish());
        page.addView(text, new FrameLayout.LayoutParams(Ui.FILL, Ui.FILL));
        setContentView(page);
        view.getHolder().setFixedSize(WIDTH, HEIGHT);
        view.getHolder().addCallback(this);
        if (!allowed()) requestPermissions(new String[] {Manifest.permission.CAMERA}, 1);
    }

    private boolean allowed() {
        return checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED;
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] names, int[] results) {
        if (allowed()) open();
        else text.say("Without the camera permission the app can't read the QR code.");
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        preview = holder;
        open();
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        preview = null;
        close();
    }

    private void open() {
        if (!allowed() || preview == null || thread != null) return;
        thread = new HandlerThread("camera");
        thread.start();
        work = new Handler(thread.getLooper());
        images = ImageReader.newInstance(WIDTH, HEIGHT, ImageFormat.YUV_420_888, 2);
        images.setOnImageAvailableListener(this::look, work);
        try {
            final CameraManager manager = getSystemService(CameraManager.class);
            String id = null;
            for (String one : manager.getCameraIdList()) {
                final Integer facing = manager.getCameraCharacteristics(one).get(CameraCharacteristics.LENS_FACING);
                if (facing != null && facing == CameraCharacteristics.LENS_FACING_BACK) {
                    id = one;
                    break;
                }
            }
            if (id == null) {
                text.say("No camera found on the back of this device.");
                return;
            }
            manager.openCamera(id, opened, work);
        } catch (CameraAccessException | SecurityException e) {
            failed();
        }
    }

    private void failed() {
        runOnUiThread(() -> text.say("The camera doesn't start. Close other apps that use it, then try again."));
    }

    private final CameraDevice.StateCallback opened = new CameraDevice.StateCallback() {
        @Override
        public void onOpened(CameraDevice device) {
            final SurfaceHolder to = preview;
            final ImageReader from = images;
            if (to == null || from == null) {
                device.close();
                return;
            }
            camera = device;
            try {
                final CaptureRequest.Builder request = device.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
                request.addTarget(to.getSurface());
                request.addTarget(from.getSurface());
                request.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE);
                device.createCaptureSession(Arrays.asList(to.getSurface(), from.getSurface()),
                        new CameraCaptureSession.StateCallback() {
                            @Override
                            public void onConfigured(CameraCaptureSession session) {
                                try {
                                    session.setRepeatingRequest(request.build(), null, work);
                                } catch (CameraAccessException | IllegalStateException e) {
                                    failed();
                                }
                            }

                            @Override
                            public void onConfigureFailed(CameraCaptureSession session) {
                                failed();
                            }
                        }, work);
            } catch (CameraAccessException | IllegalStateException | IllegalArgumentException e) {
                failed();
            }
        }

        @Override
        public void onDisconnected(CameraDevice device) {
            device.close();
        }

        @Override
        public void onError(CameraDevice device, int error) {
            device.close();
            failed();
        }
    };

    private void look(ImageReader from) {
        try (Image image = from.acquireLatestImage()) {
            if (image == null || done) return;
            final Image.Plane plane = image.getPlanes()[0];  // brightness only
            final ByteBuffer buffer = plane.getBuffer();
            final byte[] grey = new byte[buffer.remaining()];
            buffer.get(grey);
            final int stride = plane.getRowStride();
            final int rows = Math.min(image.getHeight(), (grey.length + stride - image.getWidth()) / stride);
            final String found = new QRCodeReader().decode(new BinaryBitmap(new HybridBinarizer(
                    new PlanarYUVLuminanceSource(grey, stride, rows, 0, 0, image.getWidth(), rows, false)))).getText();
            runOnUiThread(() -> found(found));
        } catch (ReaderException e) {
            // No QR code in this picture: the next one.
        } catch (IllegalStateException e) {
            // The camera is closing.
        }
    }

    private void found(String code) {
        if (done || isFinishing()) return;
        final String lower = code.toLowerCase(Locale.ROOT);
        if (lower.startsWith("otpauth-migration:")) {
            text.say("That is Google Authenticator's export of several codes. Scan the website's own QR code instead.");
        } else if (!lower.startsWith("otpauth://totp/")) {
            text.say("That QR code is not for 2FA codes.");
        } else {
            done = true;
            text.say("Sending it to the Sticky\u2026");
            close();
            LinkService.scanEnd = this::ended;
            main.postDelayed(late, 10000);
            sending = true;
            LinkService.sendScan(code);
        }
    }

    /** The whole page green or red, until tapped. */
    private void ended(boolean added, String what) {
        main.removeCallbacks(late);
        sending = false;
        LinkService.scanEnd = null;
        if (isFinishing() || isDestroyed()) return;
        page.removeAllViews();
        page.addView(ScanLook.result(this, added, what, v -> finish(),
                !added && LinkService.scanWanted() ? v -> recreate() : null), new FrameLayout.LayoutParams(Ui.FILL, Ui.FILL));
        page.requestApplyInsets();
    }

    /** Left with Done, Cancel or back: no code is coming. Try again is not leaving. */
    @Override
    protected void onPause() {
        super.onPause();
        if (isFinishing() && !sending) LinkService.leaveScan();
    }

    @Override
    protected void onDestroy() {
        main.removeCallbacks(late);
        LinkService.scanEnd = null;
        super.onDestroy();
    }

    private void close() {
        if (camera != null) camera.close();
        camera = null;
        if (thread != null) thread.quitSafely();
        thread = null;
        if (images != null) images.close();
        images = null;
    }
}
