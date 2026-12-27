package com.apexpass.engine;

import android.app.NativeActivity;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.View;
import android.view.WindowManager;
import android.database.Cursor;
import android.provider.OpenableColumns;
import android.view.Display;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;

/**
 * Lightweight NativeActivity host for the custom C++20 Vulkan ApexEngine.
 * Handles immersive sticky fullscreen, display cutouts, and Storage Access Framework
 * file import for custom 3D car models (.obj / .stl / .glb / .gltf / .fbx).
 */
public class ApexActivity extends NativeActivity {
    private static final int REQ_PICK_MODEL = 4107;
    private static final int REQ_PICK_DRIVER = 4109;
    private static ApexActivity sInstance;

    static {
        System.loadLibrary("apexpass");
    }

    private static native void nativeOnModelPicked(String fileName, byte[] data);
    private static native void nativeOnDriverImported(String driverId);
    private static native void nativeOnP2pConnected(String groupOwnerIp, boolean isGroupOwner);
    private static native void nativeOnP2pStatus(String status);
    private ApexP2pBridge p2pBridge;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        sInstance = this;
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(lp);
        }
        p2pBridge = new ApexP2pBridge(this, new ApexP2pBridge.PeerCallback() {
            @Override public void onConnected(String groupOwnerIp, boolean isGroupOwner) {
                nativeOnP2pConnected(groupOwnerIp, isGroupOwner);
            }
            @Override public void onStatus(String msg) {
                nativeOnP2pStatus(msg);
            }
        });
        applyImmersiveFullscreen();
    }

    @Override
    protected void onDestroy() {
        if (p2pBridge != null) p2pBridge.destroy();
        super.onDestroy();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            applyImmersiveFullscreen();
        }
    }

    @SuppressWarnings("deprecation")
    private void applyImmersiveFullscreen() {
        View decor = getWindow().getDecorView();
        decor.setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
            | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_FULLSCREEN
        );
    }

    public static void openModelPickerFromNative() {
        final ApexActivity act = sInstance;
        if (act == null) return;
        act.runOnUiThread(() -> {
            try {
                Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                intent.addCategory(Intent.CATEGORY_OPENABLE);
                intent.setType("*/*");
                act.startActivityForResult(intent, REQ_PICK_MODEL);
            } catch (Throwable ignored) {}
        });
    }

    public static void setVrrTargetFromNative(final boolean enabled, final float targetHz) {
        final ApexActivity act = sInstance;
        if (act == null) return;
        act.runOnUiThread(() -> {
            try {
                WindowManager.LayoutParams lp = act.getWindow().getAttributes();
                if (!enabled) {
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
                        lp.preferredDisplayModeId = 0;
                    }
                    lp.preferredRefreshRate = 0.0f;
                    act.getWindow().setAttributes(lp);
                    return;
                }
                Display disp = (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R)
                    ? act.getDisplay()
                    : act.getWindowManager().getDefaultDisplay();
                if (disp == null) return;
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
                    Display.Mode cur = disp.getMode();
                    Display.Mode[] modes = disp.getSupportedModes();
                    Display.Mode best = cur;
                    float bestDiff = Math.abs(cur.getRefreshRate() - targetHz);
                    float maxHz = cur.getRefreshRate();
                    for (Display.Mode m : modes) {
                        if (m.getPhysicalWidth() == cur.getPhysicalWidth()
                            && m.getPhysicalHeight() == cur.getPhysicalHeight()) {
                            float hz = m.getRefreshRate();
                            float diff = Math.abs(hz - targetHz);
                            if (hz > maxHz || (hz == maxHz && diff < bestDiff)) {
                                maxHz = hz;
                            }
                            if (targetHz >= 90.0f) {
                                if (hz > best.getRefreshRate() || (hz == best.getRefreshRate() && diff < bestDiff)) {
                                    best = m; bestDiff = diff;
                                }
                            } else if (diff < bestDiff) {
                                best = m; bestDiff = diff;
                            }
                        }
                    }
                    lp.preferredDisplayModeId = best.getModeId();
                    lp.preferredRefreshRate = best.getRefreshRate();
                } else {
                    lp.preferredRefreshRate = targetHz;
                }
                act.getWindow().setAttributes(lp);
            } catch (Throwable ignored) {}
        });
    }

    private String queryDisplayName(Uri uri) {
        String name = "custom_car.glb";
        try (Cursor c = getContentResolver().query(uri, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int idx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) name = c.getString(idx);
            }
        } catch (Throwable ignored) {}
        return name;
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQ_PICK_MODEL && resultCode == RESULT_OK && data != null && data.getData() != null) {
            final Uri uri = data.getData();
            new Thread(() -> {
                try (InputStream is = getContentResolver().openInputStream(uri)) {
                    if (is == null) return;
                    ByteArrayOutputStream bos = new ByteArrayOutputStream();
                    byte[] buf = new byte[16384];
                    int n;
                    while ((n = is.read(buf)) != -1) {
                        bos.write(buf, 0, n);
                    }
                    nativeOnModelPicked(queryDisplayName(uri), bos.toByteArray());
                } catch (Throwable ignored) {}
            }).start();
        } else if (requestCode == REQ_PICK_DRIVER && resultCode == RESULT_OK && data != null && data.getData() != null) {
            final Uri uri = data.getData();
            new Thread(() -> {
                String id = ApexDriverBridge.extractDriverZip(ApexActivity.this, uri, queryDisplayName(uri));
                nativeOnDriverImported(id != null ? id : "");
            }).start();
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == 4108 && p2pBridge != null && p2pBridge.hasWifiDirectPerm()) {
            p2pBridge.startWifiDirectDiscovery();
        }
    }

    public static void openDriverPickerFromNative() {
        final ApexActivity act = sInstance;
        if (act == null) return;
        act.runOnUiThread(() -> {
            try {
                Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                intent.addCategory(Intent.CATEGORY_OPENABLE);
                intent.setType("*/*");
                act.startActivityForResult(intent, REQ_PICK_DRIVER);
            } catch (Throwable ignored) {}
        });
    }

    public static void saveScreenshotToGalleryFromNative(final String fileName, final byte[] pngBytes) {
        final ApexActivity act = sInstance;
        if (act == null || pngBytes == null) return;
        new Thread(() -> ApexDriverBridge.saveScreenshotToGallery(act, pngBytes, fileName != null ? fileName : "apex_shot.png")).start();
    }

    public static void setMulticastLockFromNative(final boolean hold) {
        final ApexActivity act = sInstance;
        if (act == null || act.p2pBridge == null) return;
        act.runOnUiThread(() -> act.p2pBridge.setMulticastHeld(hold));
    }

    public static void startWifiDirectFromNative() {
        final ApexActivity act = sInstance;
        if (act == null || act.p2pBridge == null) return;
        act.runOnUiThread(() -> act.p2pBridge.startWifiDirectDiscovery());
    }

    public static void copyTextFromNative(final String text) {
        final ApexActivity act = sInstance;
        if (act == null || act.p2pBridge == null) return;
        act.runOnUiThread(() -> act.p2pBridge.copyText(text != null ? text : ""));
    }

    public static String readClipboardFromNative() {
        final ApexActivity act = sInstance;
        if (act == null || act.p2pBridge == null) return "";
        final String[] res = new String[]{""};
        final java.util.concurrent.CountDownLatch latch = new java.util.concurrent.CountDownLatch(1);
        act.runOnUiThread(() -> {
            try {
                res[0] = act.p2pBridge.readClipboardText();
            } catch (Throwable ignored) {
                res[0] = "";
            } finally {
                latch.countDown();
            }
        });
        try {
            latch.await(250, java.util.concurrent.TimeUnit.MILLISECONDS);
        } catch (InterruptedException ignored) {}
        return res[0] != null ? res[0] : "";
    }

    public static String getLocalIpv4FromNative() {
        final ApexActivity act = sInstance;
        if (act == null || act.p2pBridge == null) return "";
        try {
            return act.p2pBridge.getLocalIpv4();
        } catch (Throwable ignored) {
            return "";
        }
    }
}
