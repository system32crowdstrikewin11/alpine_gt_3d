package com.apexpass.engine;

import android.Manifest;
import android.app.AlertDialog;
import android.app.NativeActivity;
import android.content.ComponentName;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.util.Log;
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
    private boolean shizukuAutoTried = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        sInstance = this;
        super.onCreate(savedInstanceState);
        ApexShizukuBridge.init(this);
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
                        Toast.makeText(ApexActivity.this, "Network still blocked — try Permissions button or reinstall if upgraded from v1.6.0.", Toast.LENGTH_LONG).show();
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
        ApexShizukuBridge.destroy();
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

    private void tryGrantNetworkViaShizuku(final boolean silentAuto, final boolean fallbackToDialogOnFail) {
        if (isFinishing() || isDestroyed()) return;
        if (!silentAuto) {
            runOnUiThread(() -> Toast.makeText(ApexActivity.this, "Requesting Shizuku to unlock Internet access...", Toast.LENGTH_SHORT).show());
        }
        ApexShizukuBridge.grantSelfNetworkAccess(this, !silentAuto, (executed, permDenied, detail) -> {
            final boolean sockNow = probeUdpSocketAllowed();
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) return;
                applyImmersiveFullscreen();
                if (sockNow) {
                    Toast.makeText(ApexActivity.this, "Internet & multiplayer access granted via Shizuku!", Toast.LENGTH_SHORT).show();
                    nativeOnP2pStatus("NETWORK READY");
                } else if (executed) {
                    // Android kernel attaches AID_INET group on process start; offer 1-tap relaunch if still blocked
                    showShizukuRestartDialog();
                } else if (permDenied) {
                    Toast.makeText(ApexActivity.this, "Shizuku denied — opening network settings.", Toast.LENGTH_SHORT).show();
                    if (fallbackToDialogOnFail) showNetworkPermissionDialog(true, true);
                } else if (fallbackToDialogOnFail) {
                    showNetworkPermissionDialog(!silentAuto, true);
                }
            });
        });
    }

    private void showShizukuRestartDialog() {
        if (isFinishing() || isDestroyed() || netDialogShowing) return;
        netDialogShowing = true;
        try {
            new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Internet Granted via Shizuku")
                .setMessage("Shizuku granted INTERNET & cleared network restrictions for APEX PASS.\n\nAndroid requires a quick relaunch so this process receives the updated network group.")
                .setCancelable(true)
                .setPositiveButton("Restart Now", (d, w) -> {
                    netDialogShowing = false;
                    Toast.makeText(ApexActivity.this, "Restarting APEX PASS...", Toast.LENGTH_SHORT).show();
                    ApexShizukuBridge.restartSelfViaShizuku(ApexActivity.this);
                })
                .setNegativeButton("Later", (d, w) -> {
                    netDialogShowing = false;
                    applyImmersiveFullscreen();
                })
                .setOnCancelListener(d -> {
                    netDialogShowing = false;
                    applyImmersiveFullscreen();
                })
                .show();
        } catch (Throwable ignored) {
            netDialogShowing = false;
        }
    }

    private void checkNetworkPermissionsAsync(final boolean forceShow) {
        if (isFinishing() || isDestroyed()) return;
        new Thread(() -> {
            final boolean sockOk = probeUdpSocketAllowed();
            final boolean wifiOk = (p2pBridge != null && p2pBridge.hasWifiDirectPerm());
            if (sockOk && wifiOk) return;
            if (!sockOk && !shizukuAutoTried && ApexShizukuBridge.isBinderAlive() && ApexShizukuBridge.isPermissionGranted()) {
                shizukuAutoTried = true;
                tryGrantNetworkViaShizuku(true, true);
                return;
            }
            runOnUiThread(() -> showNetworkPermissionDialog(forceShow, !sockOk));
        }).start();
    }

    private boolean hasMiuiSecurityCenter() {
        try {
            getPackageManager().getPackageInfo("com.miui.securitycenter", 0);
            return true;
        } catch (Throwable ignored) {
            String mfg = (Build.MANUFACTURER != null ? Build.MANUFACTURER : "").toLowerCase();
            String brand = (Build.BRAND != null ? Build.BRAND : "").toLowerCase();
            return mfg.contains("xiaomi") || mfg.contains("redmi") || mfg.contains("poco")
                || brand.contains("xiaomi") || brand.contains("redmi") || brand.contains("poco");
        }
    }

    private boolean tryLaunchDirectIntent(Intent intent, String label) {
        try {
            startActivity(intent);
            Log.i("ApexPass", "Opened direct network settings: " + label);
            Toast.makeText(ApexActivity.this, "Opened " + label, Toast.LENGTH_LONG).show();
            return true;
        } catch (Throwable t) {
            Log.w("ApexPass", "Skipped " + label + ": " + t.getClass().getSimpleName() + ": " + t.getMessage());
            return false;
        }
    }

    private void openDirectNetworkAccessSettings(final boolean preferPermissions) {
        final String pkg = getPackageName();
        final int uid = getApplicationInfo().uid;
        final Uri pkgUri = Uri.fromParts("package", pkg, null);
        String appLabel = "APEX PASS";
        try {
            CharSequence cs = getApplicationInfo().loadLabel(getPackageManager());
            if (cs != null && cs.length() > 0) appLabel = cs.toString();
        } catch (Throwable ignored) {}

        final boolean isMiui = hasMiuiSecurityCenter();

        // Build MIUI / HyperOS candidates (verified exported/common Security Center activities).
        final Intent miuiFirewall = new Intent()
            .setComponent(new ComponentName(
                "com.miui.securitycenter",
                "com.miui.networkassistant.ui.activity.FirewallActivity"))
            .putExtra("package_name", pkg)
            .putExtra("extra_pkgname", pkg)
            .putExtra("package_uid", uid)
            .putExtra("app_uid", uid);

        final Intent miuiAppDetail = new Intent("miui.intent.action.APP_MANAGER_APPLICATION_DETAIL")
            .setComponent(new ComponentName(
                "com.miui.securitycenter",
                "com.miui.appmanager.ApplicationsDetailsActivity"))
            .putExtra("package_name", pkg)
            .putExtra("extra_pkgname", pkg)
            .putExtra("package_uid", uid)
            .putExtra("package_label", appLabel);

        final Intent miuiAppDetailImplicit = new Intent("miui.intent.action.APP_MANAGER_APPLICATION_DETAIL")
            .setPackage("com.miui.securitycenter")
            .putExtra("package_name", pkg)
            .putExtra("extra_pkgname", pkg)
            .putExtra("package_uid", uid)
            .putExtra("package_label", appLabel);

        final Intent miuiPermEditor = new Intent("miui.intent.action.APP_PERM_EDITOR")
            .setComponent(new ComponentName(
                "com.miui.securitycenter",
                "com.miui.permcenter.permissions.PermissionsEditorActivity"))
            .putExtra("extra_pkgname", pkg);

        final Intent miuiPermEditorLegacy = new Intent("miui.intent.action.APP_PERM_EDITOR")
            .setComponent(new ComponentName(
                "com.miui.securitycenter",
                "com.miui.permcenter.permissions.AppPermissionsEditorActivity"))
            .putExtra("extra_pkgname", pkg);

        final Intent miuiPermEditorImplicit = new Intent("miui.intent.action.APP_PERM_EDITOR")
            .setPackage("com.miui.securitycenter")
            .putExtra("extra_pkgname", pkg);

        // Universal AOSP / LineageOS / GrapheneOS / CalyxOS / OEM candidates.
        final Intent aospBgData = new Intent(Settings.ACTION_IGNORE_BACKGROUND_DATA_RESTRICTIONS_SETTINGS)
            .setData(pkgUri);
        final Intent aospManagePerms = new Intent("android.intent.action.MANAGE_APP_PERMISSIONS")
            .putExtra("android.intent.extra.PACKAGE_NAME", pkg);
        final Intent aospDataSummary = new Intent()
            .setComponent(new ComponentName(
                "com.android.settings",
                "com.android.settings.Settings$DataUsageSummaryActivity"));
        final Intent aospAppInfo = new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS)
            .setData(pkgUri);

        if (preferPermissions) {
            if (isMiui) {
                if (tryLaunchDirectIntent(miuiPermEditor, "HyperOS/MIUI Permissions — enable Network/Wi-Fi")) return;
                if (tryLaunchDirectIntent(miuiPermEditorLegacy, "MIUI Permissions — enable Network/Wi-Fi")) return;
                if (tryLaunchDirectIntent(miuiPermEditorImplicit, "Security Permissions — enable Network/Wi-Fi")) return;
            }
            if (tryLaunchDirectIntent(aospManagePerms, "App Permissions — enable Network access")) return;
            if (isMiui) {
                if (tryLaunchDirectIntent(miuiAppDetail, "HyperOS/MIUI App Controls — allow Network/Data")) return;
                if (tryLaunchDirectIntent(miuiAppDetailImplicit, "Security App Controls — allow Network/Data")) return;
            }
            if (tryLaunchDirectIntent(aospBgData, "Data Restrictions — allow network data")) return;
            if (tryLaunchDirectIntent(aospAppInfo, "App Info — check Permissions & Data")) return;
        } else {
            if (isMiui) {
                if (tryLaunchDirectIntent(miuiFirewall, "HyperOS/MIUI Firewall — enable Wi-Fi & Mobile data")) return;
                if (tryLaunchDirectIntent(miuiAppDetail, "HyperOS/MIUI App Controls — allow Network/Data")) return;
                if (tryLaunchDirectIntent(miuiAppDetailImplicit, "Security App Controls — allow Network/Data")) return;
                if (tryLaunchDirectIntent(miuiPermEditor, "HyperOS/MIUI Permissions — enable Network/Wi-Fi")) return;
                if (tryLaunchDirectIntent(miuiPermEditorLegacy, "MIUI Permissions — enable Network/Wi-Fi")) return;
                if (tryLaunchDirectIntent(miuiPermEditorImplicit, "Security Permissions — enable Network/Wi-Fi")) return;
            }
            if (tryLaunchDirectIntent(aospBgData, "Data Restrictions — allow network data")) return;
            if (tryLaunchDirectIntent(aospManagePerms, "App Permissions — enable Network access")) return;
            if (tryLaunchDirectIntent(aospDataSummary, "Data Usage — allow Wi-Fi & Mobile data")) return;
            if (tryLaunchDirectIntent(aospAppInfo, "App Info — enable Wi-Fi & Mobile data")) return;
        }

        Toast.makeText(ApexActivity.this, "Open Android Settings > Apps > APEX PASS > Network/Data.", Toast.LENGTH_LONG).show();
    }

    private void showNetworkPermissionDialog(final boolean forceShow, final boolean netBlocked) {
        if (isFinishing() || isDestroyed() || netDialogShowing) return;
        final SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        if (!forceShow && !netBlocked && prefs.getBoolean(KEY_NET_DISMISSED, false)) return;

        final boolean needWifiPerm = (p2pBridge != null && !p2pBridge.hasWifiDirectPerm());
        final boolean shizukuReady = ApexShizukuBridge.isBinderAlive();
        final String title = netBlocked ? "Allow Internet & Network Access" : "Allow Multiplayer Access";
        final String msg = netBlocked
            ? (shizukuReady
                ? "This ROM is blocking socket/network access for APEX PASS.\n\nShizuku is detected! Tap \"Grant via Shizuku\" to automatically unlock Internet & firewall permissions, or \"Settings\" to open Network/Firewall settings manually."
                : "This ROM is blocking socket/network access for APEX PASS (often a hidden firewall toggle).\n\nTap \"Allow\" to open Network/Firewall settings, or start Shizuku and tap \"Shizuku / Perms\" to auto-grant Internet access.")
            : "Allow Nearby Wi-Fi Devices so LAN and Wi-Fi Direct P2P multiplayer can discover and connect to friends without a server.";
        final String posLabel = (netBlocked && shizukuReady) ? "Grant via Shizuku" : "Allow";

        netDialogShowing = true;
        try {
            AlertDialog.Builder builder = new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(title)
                .setMessage(msg)
                .setCancelable(true)
                .setPositiveButton(posLabel, (dialog, which) -> {
                    netDialogShowing = false;
                    prefs.edit().putBoolean(KEY_NET_DISMISSED, false).apply();
                    if (netBlocked) {
                        if (ApexShizukuBridge.isBinderAlive()) {
                            tryGrantNetworkViaShizuku(false, false);
                        } else {
                            openedSettingsForNet = true;
                            openDirectNetworkAccessSettings(false);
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
                });

            if (netBlocked) {
                builder.setNeutralButton(shizukuReady ? "Settings" : "Shizuku / Perms", (dialog, which) -> {
                    netDialogShowing = false;
                    prefs.edit().putBoolean(KEY_NET_DISMISSED, false).apply();
                    if (!shizukuReady && ApexShizukuBridge.isBinderAlive()) {
                        tryGrantNetworkViaShizuku(false, false);
                    } else {
                        openedSettingsForNet = true;
                        openDirectNetworkAccessSettings(!shizukuReady);
                    }
                    applyImmersiveFullscreen();
                });
            }
            builder.show();
        } catch (Throwable t) {
            netDialogShowing = false;
            Toast.makeText(this, "Enable network & Nearby Devices in App Permissions for multiplayer.", Toast.LENGTH_LONG).show();
        }
    }

    public static void requestNetworkPermFromNative(final boolean netBlocked) {
        final ApexActivity act = sInstance;
        if (act == null) return;
        act.runOnUiThread(() -> {
            if (netBlocked) {
                if (ApexShizukuBridge.isBinderAlive() && ApexShizukuBridge.isPermissionGranted()) {
                    act.tryGrantNetworkViaShizuku(false, true);
                } else {
                    act.showNetworkPermissionDialog(true, true);
                }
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

    public static String saveTextToDownloads(String fileName, String content) {
        ApexActivity act = sInstance;
        if (act == null || fileName == null || content == null) return "";
        byte[] bytes = content.getBytes(java.nio.charset.StandardCharsets.UTF_8);
        // 1) Android 10+ MediaStore.Downloads -> saves straight to /sdcard/Download/ with ZERO storage permission!
        if (Build.VERSION.SDK_INT >= 29) {
            try {
                android.content.ContentResolver cr = act.getContentResolver();
                android.net.Uri col = android.provider.MediaStore.Downloads.EXTERNAL_CONTENT_URI;
                cr.delete(col, android.provider.MediaStore.MediaColumns.DISPLAY_NAME + "=?", new String[]{fileName});
                android.content.ContentValues cv = new android.content.ContentValues();
                cv.put(android.provider.MediaStore.MediaColumns.DISPLAY_NAME, fileName);
                cv.put(android.provider.MediaStore.MediaColumns.MIME_TYPE, fileName.endsWith(".json") ? "application/json" : "text/plain");
                cv.put(android.provider.MediaStore.MediaColumns.RELATIVE_PATH, android.os.Environment.DIRECTORY_DOWNLOADS);
                android.net.Uri uri = cr.insert(col, cv);
                if (uri != null) {
                    try (java.io.OutputStream os = cr.openOutputStream(uri)) {
                        if (os != null) { os.write(bytes); os.flush(); return "/sdcard/Download/" + fileName; }
                    }
                }
            } catch (Throwable ignored) {}
        }
        // 2) Fallback: direct /sdcard/Download or app external Downloads folder
        for (java.io.File dir : new java.io.File[]{
                android.os.Environment.getExternalStoragePublicDirectory(android.os.Environment.DIRECTORY_DOWNLOADS),
                act.getExternalFilesDir(android.os.Environment.DIRECTORY_DOWNLOADS)
        }) {
            if (dir == null) continue;
            try {
                if (!dir.exists()) dir.mkdirs();
                java.io.File out = new java.io.File(dir, fileName);
                try (java.io.FileOutputStream fos = new java.io.FileOutputStream(out)) {
                    fos.write(bytes); fos.flush(); return out.getAbsolutePath();
                }
            } catch (Throwable ignored) {}
        }
        return "";
    }

}
