package com.apexpass.engine;

import android.content.ComponentName;
import android.content.Context;
import android.content.ServiceConnection;
import android.content.pm.PackageManager;
import android.os.IBinder;
import android.os.Parcel;
import android.util.Log;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import rikka.shizuku.Shizuku;

/**
 * Shizuku API bridge for APEX PASS.
 * Fallback self-healer when the ROM blocks INTERNET / UDP sockets or Wi-Fi Direct permissions:
 * grants permissions + clears per-app netpolicy/appops firewall restrictions via Shizuku UserService.
 */
public final class ApexShizukuBridge {
    public static final int REQUEST_CODE_SHIZUKU = 6001;
    private static final String TAG = "ApexShizuku";

    public static final class ExecResult {
        public final int exitCode;
        public final String output;
        public ExecResult(int exitCode, String output) {
            this.exitCode = exitCode;
            this.output = output != null ? output : "";
        }
    }

    public interface GrantCallback {
        void onComplete(boolean executed, boolean permissionDenied, String detail);
    }

    private static volatile Context appContext;
    private static volatile IBinder remoteBinder;
    private static volatile boolean binding = false;
    private static volatile boolean listenersAttached = false;
    private static volatile int remoteUid = -1;
    private static volatile CountDownLatch bindLatch;
    private static volatile Runnable pendingAfterPermission;
    private static volatile Runnable pendingOnDenied;

    private static final Shizuku.OnBinderReceivedListener binderReceivedListener = () -> {
        if (isPermissionGranted()) {
            bindIfNeeded();
        }
    };

    private static final Shizuku.OnBinderDeadListener binderDeadListener = () -> {
        remoteBinder = null;
        binding = false;
        remoteUid = -1;
    };

    private static final Shizuku.OnRequestPermissionResultListener permissionListener =
        (reqCode, grantResult) -> {
            if (reqCode != REQUEST_CODE_SHIZUKU) return;
            if (grantResult == PackageManager.PERMISSION_GRANTED) {
                bindIfNeeded();
                Runnable next = pendingAfterPermission;
                pendingAfterPermission = null;
                pendingOnDenied = null;
                if (next != null) {
                    new Thread(next, "ApexShizukuGrant").start();
                }
            } else {
                pendingAfterPermission = null;
                Runnable denied = pendingOnDenied;
                pendingOnDenied = null;
                if (denied != null) denied.run();
            }
        };

    private static final ServiceConnection userServiceConn = new ServiceConnection() {
        @Override
        public void onServiceConnected(ComponentName name, IBinder service) {
            binding = false;
            if (service != null && service.pingBinder()) {
                remoteBinder = service;
                remoteUid = queryRemoteUid(service);
                Log.i(TAG, "Shizuku UserService connected (uid=" + remoteUid + ")");
            } else {
                remoteBinder = null;
                remoteUid = -1;
            }
            CountDownLatch l = bindLatch;
            if (l != null) l.countDown();
        }

        @Override
        public void onServiceDisconnected(ComponentName name) {
            remoteBinder = null;
            binding = false;
            remoteUid = -1;
        }
    };

    private ApexShizukuBridge() {}

    public static void init(Context context) {
        if (context == null) return;
        appContext = context.getApplicationContext();
        if (!listenersAttached) {
            listenersAttached = true;
            try {
                Shizuku.addBinderReceivedListenerSticky(binderReceivedListener);
                Shizuku.addBinderDeadListener(binderDeadListener);
                Shizuku.addRequestPermissionResultListener(permissionListener);
            } catch (Throwable t) {
                Log.w(TAG, "Shizuku listener init failed: " + t.getMessage());
            }
        }
        if (isBinderAlive() && isPermissionGranted()) {
            bindIfNeeded();
        }
    }

    public static void destroy() {
        pendingAfterPermission = null;
        pendingOnDenied = null;
        if (listenersAttached) {
            listenersAttached = false;
            try {
                Shizuku.removeBinderReceivedListener(binderReceivedListener);
                Shizuku.removeBinderDeadListener(binderDeadListener);
                Shizuku.removeRequestPermissionResultListener(permissionListener);
            } catch (Throwable ignored) {}
        }
    }

    public static boolean isBinderAlive() {
        try {
            return Shizuku.pingBinder();
        } catch (Throwable ignored) {
            return false;
        }
    }

    public static boolean isPermissionGranted() {
        try {
            if (!isBinderAlive() || Shizuku.isPreV11()) return false;
            return Shizuku.checkSelfPermission() == PackageManager.PERMISSION_GRANTED;
        } catch (Throwable ignored) {
            return false;
        }
    }

    public static boolean isConnected() {
        IBinder b = remoteBinder;
        if (b == null) return false;
        try {
            return b.isBinderAlive() && b.pingBinder();
        } catch (Throwable ignored) {
            return false;
        }
    }

    public static void bindIfNeeded() {
        Context ctx = appContext;
        if (ctx == null || isConnected() || binding) return;
        if (!isBinderAlive() || !isPermissionGranted()) return;
        binding = true;
        bindLatch = new CountDownLatch(1);
        try {
            Shizuku.UserServiceArgs args = new Shizuku.UserServiceArgs(
                    new ComponentName(ctx.getPackageName(), ApexShizukuService.class.getName()))
                .daemon(false)
                .tag("apex_shizuku_v1")
                .processNameSuffix("shizuku_svc")
                .debuggable(false)
                .version(1);
            Shizuku.bindUserService(args, userServiceConn);
        } catch (Throwable t) {
            binding = false;
            CountDownLatch l = bindLatch;
            if (l != null) l.countDown();
            Log.w(TAG, "bindUserService failed: " + t.getMessage());
        }
    }

    private static boolean ensureBoundBlocking(long timeoutMs) {
        if (isConnected()) return true;
        if (!isBinderAlive() || !isPermissionGranted()) return false;
        bindIfNeeded();
        CountDownLatch l = bindLatch;
        if (l != null) {
            try {
                l.await(timeoutMs, TimeUnit.MILLISECONDS);
            } catch (InterruptedException ignored) {}
        }
        return isConnected();
    }

    private static int queryRemoteUid(IBinder binder) {
        if (binder == null) return -1;
        Parcel data = Parcel.obtain();
        Parcel reply = Parcel.obtain();
        try {
            data.writeInterfaceToken(ApexShizukuService.DESCRIPTOR);
            binder.transact(ApexShizukuService.TX_GET_UID, data, reply, 0);
            reply.readException();
            return reply.readInt();
        } catch (Throwable ignored) {
            return -1;
        } finally {
            data.recycle();
            reply.recycle();
        }
    }

    public static ExecResult exec(String command) {
        IBinder binder = remoteBinder;
        if (binder == null) return new ExecResult(-1, "Shizuku service not bound");
        Parcel data = Parcel.obtain();
        Parcel reply = Parcel.obtain();
        try {
            data.writeInterfaceToken(ApexShizukuService.DESCRIPTOR);
            data.writeString(command);
            binder.transact(ApexShizukuService.TX_EXEC, data, reply, 0);
            reply.readException();
            int rc = reply.readInt();
            String out = reply.readString();
            return new ExecResult(rc, out);
        } catch (Throwable t) {
            return new ExecResult(-1, t.getMessage());
        } finally {
            data.recycle();
            reply.recycle();
        }
    }

    /**
     * Grants INTERNET + Wi-Fi/P2P permissions and clears ROM netpolicy/appops network blocks
     * for com.apexpass.engine using Shizuku. Prompts for Shizuku permission if needed.
     */
    public static void grantSelfNetworkAccess(Context context, boolean allowPrompt, GrantCallback cb) {
        if (context != null && appContext == null) init(context);
        final Context ctx = appContext != null ? appContext : context;
        if (ctx == null) {
            if (cb != null) cb.onComplete(false, false, "No context");
            return;
        }
        if (!isBinderAlive()) {
            if (cb != null) cb.onComplete(false, false, "Shizuku is not running");
            return;
        }
        try {
            if (Shizuku.isPreV11()) {
                if (cb != null) cb.onComplete(false, false, "Shizuku v11+ required");
                return;
            }
        } catch (Throwable t) {
            if (cb != null) cb.onComplete(false, false, "Shizuku unavailable");
            return;
        }

        final Runnable execGrant = () -> {
            if (!ensureBoundBlocking(4000)) {
                if (cb != null) cb.onComplete(false, false, "Could not bind Shizuku UserService");
                return;
            }
            String pkg = ctx.getPackageName();
            int uid = ctx.getApplicationInfo().uid;
            String cmd =
                "PKG='" + pkg + "'; U='" + uid + "'; " +
                "pm grant \"$PKG\" android.permission.INTERNET 2>/dev/null || true; " +
                "pm grant \"$PKG\" android.permission.ACCESS_NETWORK_STATE 2>/dev/null || true; " +
                "pm grant \"$PKG\" android.permission.ACCESS_WIFI_STATE 2>/dev/null || true; " +
                "pm grant \"$PKG\" android.permission.CHANGE_WIFI_STATE 2>/dev/null || true; " +
                "pm grant \"$PKG\" android.permission.CHANGE_WIFI_MULTICAST_STATE 2>/dev/null || true; " +
                "pm grant \"$PKG\" android.permission.NEARBY_WIFI_DEVICES 2>/dev/null || true; " +
                "pm grant \"$PKG\" android.permission.ACCESS_FINE_LOCATION 2>/dev/null || true; " +
                "cmd netpolicy set uid-policy \"$U\" 0 2>/dev/null || true; " +
                "cmd netpolicy remove restrict-background-blacklist \"$U\" 2>/dev/null || true; " +
                "cmd netpolicy add restrict-background-whitelist \"$U\" 2>/dev/null || true; " +
                "appops set \"$PKG\" INTERNET allow 2>/dev/null || true; " +
                "echo APEX_SHIZUKU_GRANT_DONE";
            ExecResult res = exec(cmd);
            boolean ok = res.output.contains("APEX_SHIZUKU_GRANT_DONE");
            Log.i(TAG, "Self-grant network rc=" + res.exitCode + " ok=" + ok + " uid=" + remoteUid);
            if (cb != null) {
                cb.onComplete(ok, false, ok ? "Granted via Shizuku (uid=" + remoteUid + ")" : res.output);
            }
        };

        if (isPermissionGranted()) {
            new Thread(execGrant, "ApexShizukuGrant").start();
        } else if (allowPrompt) {
            pendingAfterPermission = execGrant;
            pendingOnDenied = () -> {
                if (cb != null) cb.onComplete(false, true, "Shizuku permission denied");
            };
            try {
                Shizuku.requestPermission(REQUEST_CODE_SHIZUKU);
            } catch (Throwable t) {
                pendingAfterPermission = null;
                pendingOnDenied = null;
                if (cb != null) cb.onComplete(false, false, "Shizuku prompt failed");
            }
        } else {
            if (cb != null) cb.onComplete(false, false, "Shizuku permission not granted");
        }
    }

    /** Cleanly restarts APEX PASS via Shizuku so the new process inherits kernel AID_INET group. */
    public static void restartSelfViaShizuku(Context context) {
        final Context ctx = context != null ? context.getApplicationContext() : appContext;
        if (ctx == null) return;
        new Thread(() -> {
            if (!ensureBoundBlocking(2000)) return;
            String pkg = ctx.getPackageName();
            String inner = "sleep 0.35; am force-stop " + pkg + "; sleep 0.25; am start -n " + pkg + "/.ApexActivity >/dev/null 2>&1";
            String launch = "if command -v setsid >/dev/null 2>&1; then setsid sh -c '" + inner + "' </dev/null >/dev/null 2>&1 & " +
                            "else nohup sh -c '" + inner + "' </dev/null >/dev/null 2>&1 & fi";
            exec(launch);
        }, "ApexShizukuRestart").start();
    }
}
