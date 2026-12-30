package com.apexpass.engine;

import android.content.Context;
import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.Process;
import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;

/**
 * Shizuku UserService running inside Shizuku's privileged process (ADB Shell UID 2000 or Root UID 0).
 * Implemented directly on top of android.os.Binder so zero external aidl compiler is required.
 */
public class ApexShizukuService extends Binder {
    public static final String DESCRIPTOR = "com.apexpass.engine.IApexShizukuService";
    public static final int TX_GET_UID = IBinder.FIRST_CALL_TRANSACTION + 0;
    public static final int TX_EXEC = IBinder.FIRST_CALL_TRANSACTION + 1;
    // Shizuku UserService destroy transaction code = FIRST_CALL_TRANSACTION + 16777114
    public static final int TX_DESTROY = IBinder.FIRST_CALL_TRANSACTION + 16777114;
    private static final int MAX_OUT_CHARS = 65536;

    public ApexShizukuService() {
        super();
    }

    @SuppressWarnings("unused")
    public ApexShizukuService(Context context) {
        super();
    }

    private static class ExecOut {
        final int rc;
        final String text;
        ExecOut(int rc, String text) { this.rc = rc; this.text = text; }
    }

    private ExecOut runShell(String cmd) {
        if (cmd == null || cmd.trim().isEmpty()) return new ExecOut(0, "");
        java.lang.Process p = null;
        try {
            ProcessBuilder pb = new ProcessBuilder("sh", "-c", cmd);
            pb.redirectErrorStream(true);
            p = pb.start();
            StringBuilder sb = new StringBuilder(1024);
            try (BufferedReader br = new BufferedReader(
                    new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                while ((line = br.readLine()) != null) {
                    if (sb.length() < MAX_OUT_CHARS) {
                        if (sb.length() > 0) sb.append('\n');
                        sb.append(line);
                    }
                }
            }
            int rc = p.waitFor();
            return new ExecOut(rc, sb.toString());
        } catch (Throwable t) {
            return new ExecOut(-1, t.getMessage() != null ? t.getMessage() : "exec error");
        } finally {
            if (p != null) {
                try { p.destroy(); } catch (Throwable ignored) {}
            }
        }
    }

    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags)
            throws android.os.RemoteException {
        if (code == TX_DESTROY) {
            if (reply != null) reply.writeNoException();
            new Thread(() -> {
                try { Thread.sleep(40); } catch (Throwable ignored) {}
                System.exit(0);
            }).start();
            return true;
        } else if (code == TX_GET_UID) {
            data.enforceInterface(DESCRIPTOR);
            if (reply != null) {
                reply.writeNoException();
                reply.writeInt(Process.myUid());
            }
            return true;
        } else if (code == TX_EXEC) {
            data.enforceInterface(DESCRIPTOR);
            String cmd = data.readString();
            ExecOut out = runShell(cmd);
            if (reply != null) {
                reply.writeNoException();
                reply.writeInt(out.rc);
                reply.writeString(out.text);
            }
            return true;
        }
        return super.onTransact(code, data, reply, flags);
    }
}
