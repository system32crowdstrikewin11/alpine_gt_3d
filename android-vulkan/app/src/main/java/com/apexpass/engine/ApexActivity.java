package com.apexpass.engine;

import android.Manifest;
import android.app.AlertDialog;
import android.app.NativeActivity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.view.View;
import android.view.WindowManager;
import android.widget.Toast;
import java.net.DatagramSocket;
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
    private static final int REQ_NET_PERM = 4110;
    private static final String PREFS_NAME = "apex_prefs";
    private static final String KEY_NET_DISMISSED = "net_perm_dismissed";
    private static ApexActivity sInstance;

    static {
        System.loadLibrary("apexpass");
    }

    private static native void nativeOnModelPicked(String fileName, byte[] data);
    private static native void nativeOnDriverImported(String driverId);
    private static native void nativeOnP2pConnected(String groupOwnerIp, boolean isGroupOwner);
    private static native void nativeOnP2pStatus(String status);
    private ApexP2pBridge p2pBridge;
    private boolean netDialogShowing = false;
    private boolean openedSettingsForNet = false;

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
        // Probe network socket access off the UI thread so startup never stalls.
        getWindow().getDecorView().postDelayed(() -> checkNetworkPermissionsAsync(false), 650);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (openedSettingsForNet) {
            openedSettingsForNet = false;
            new Thread(() -> {
                final boolean sockOk = probeUdpSocketAllowed();
                final boolean wifiOk = (p2pBridge != null && p2pBridge.hasWifiDirectPerm());
                runOnUiThread(() -> {
                    applyImmersiveFullscreen();
                    if (sockOk && wifiOk) {
                        Toast.makeText(ApexActivity.this, "Network & multiplayer access ready!", Toast.LENGTH_SHORT).show();
                        nativeOnP2pStatus("NETWORK READY");
                    } else if (!sockOk) {
                        Toast.makeText(ApexActivity.this, "Network still blocked by OS — try uninstall & reinstall if upgraded from v1.6.0.", Toast.LENGTH_LONG).show();
                        nativeOnP2pStatus("NET BLOCKED - REINSTALL?");
                    } else if (!wifiOk) {
                        Toast.makeText(ApexActivity.this, "Tap Allow on Nearby Wi-Fi Devices for P2P discovery.", Toast.LENGTH_SHORT).show();
                        nativeOnP2pStatus("ALLOW WIFI DIRECT");
                    }
                });
            }).start();
        }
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
        applyImmersiveFullscreen();
        if (requestCode == 4108 && p2pBridge != null && p2pBridge.hasWifiDirectPerm()) {
            p2pBridge.startWifiDirectDiscovery();
        } else if (requestCode == REQ_NET_PERM) {
            boolean granted = (grantResults != null && grantResults.length > 0 && grantResults[0] == PackageManager.PERMISSION_GRANTED);
            if (granted) {
                Toast.makeText(this, "Multiplayer Wi-Fi access allowed!", Toast.LENGTH_SHORT).show();
                nativeOnP2pStatus("NETWORK READY");
            } else {
                Toast.makeText(this, "Wi-Fi Direct permission denied — enable in App Info for P2P.", Toast.LENGTH_SHORT).show();
                nativeOnP2pStatus("ALLOW WIFI DIRECT");
            }
        }
    }

    private boolean probeUdpSocketAllowed() {
        try {
            if (checkSelfPermission(Manifest.permission.INTERNET) != PackageManager.PERMISSION_GRANTED) {
                return false;
            }
        } catch (Throwable ignored) {}
        DatagramSocket ds = null;
        try {
            ds = new DatagramSocket(0);
            return true;
        } catch (Throwable t) {
            return false;
        } finally {
            if (ds != null) {
                try { ds.close(); } catch (Throwable ignored) {}
            }
        }
    }

    private void checkNetworkPermissionsAsync(final boolean forceShow) {
        if (isFinishing() || isDestroyed()) return;
        new Thread(() -> {
            final boolean sockOk = probeUdpSocketAllowed();
            final boolean wifiOk = (p2pBridge != null && p2pBridge.hasWifiDirectPerm());
            if (sockOk && wifiOk) return;
            runOnUiThread(() -> showNetworkPermissionDialog(forceShow, !sockOk));
        }).start();
    }

    private void showNetworkPermissionDialog(final boolean forceShow, final boolean netBlocked) {
        if (isFinishing() || isDestroyed() || netDialogShowing) return;
        final SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        if (!forceShow && !netBlocked && prefs.getBoolean(KEY_NET_DISMISSED, false)) return;

        final boolean needWifiPerm = (p2pBridge != null && !p2pBridge.hasWifiDirectPerm());
        final String title = netBlocked ? "Allow Network Access" : "Allow Multiplayer Access";
        final String msg = netBlocked
            ? "Android is currently blocking socket/network access for APEX PASS (often caused by OS data/Wi-Fi restriction or upgrading over v1.6.0).\n\nTap \"Allow / Settings\" to enable Wi-Fi & Mobile Data in App Info. Android does not allow apps to bypass this directly. If multiplayer stays blocked after enabling, uninstall & reinstall once."
            : "Allow Nearby Wi-Fi Devices so LAN and Wi-Fi Direct P2P multiplayer can discover and connect to friends without a server.";
        final String posLabel = netBlocked ? "Allow / Settings" : "Allow";

        netDialogShowing = true;
        try {
            new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(title)
                .setMessage(msg)
                .setCancelable(true)
                .setPositiveButton(posLabel, (dialog, which) -> {
                    netDialogShowing = false;
                    prefs.edit().putBoolean(KEY_NET_DISMISSED, false).apply();
                    if (netBlocked) {
                        openedSettingsForNet = true;
                        try {
                            Intent i = new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS);
                            i.setData(Uri.fromParts("package", getPackageName(), null));
                            startActivity(i);
                        } catch (Throwable t) {
                            Toast.makeText(ApexActivity.this, "Open Android Settings > Apps > APEX PASS > Data/Network.", Toast.LENGTH_LONG).show();
                        }
                    } else if (needWifiPerm) {
                        String perm = (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU)
                            ? Manifest.permission.NEARBY_WIFI_DEVICES
                            : Manifest.permission.ACCESS_FINE_LOCATION;
                        requestPermissions(new String[]{perm}, REQ_NET_PERM);
                    }
                    applyImmersiveFullscreen();
                })
                .setNegativeButton("Not Now", (dialog, which) -> {
                    netDialogShowing = false;
                    if (!forceShow) {
                        prefs.edit().putBoolean(KEY_NET_DISMISSED, true).apply();
                    }
                    applyImmersiveFullscreen();
                })
                .setOnCancelListener(dialog -> {
                    netDialogShowing = false;
                    applyImmersiveFullscreen();
                })
                .show();
        } catch (Throwable t) {
            netDialogShowing = false;
            Toast.makeText(this, "Enable network & Nearby Devices in App Info for multiplayer.", Toast.LENGTH_LONG).show();
        }
    }

    public static void requestNetworkPermFromNative(final boolean netBlocked) {
        final ApexActivity act = sInstance;
        if (act == null) return;
        act.runOnUiThread(() -> {
            if (netBlocked) {
                act.showNetworkPermissionDialog(true, true);
            } else {
                act.checkNetworkPermissionsAsync(true);
            }
        });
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
