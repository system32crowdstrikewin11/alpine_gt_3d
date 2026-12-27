package com.apexpass.engine;

import android.Manifest;
import android.content.BroadcastReceiver;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.net.wifi.WifiManager;
import android.net.wifi.p2p.WifiP2pConfig;
import android.net.wifi.p2p.WifiP2pDevice;
import android.net.wifi.p2p.WifiP2pDeviceList;
import android.net.wifi.p2p.WifiP2pInfo;
import android.net.wifi.p2p.WifiP2pManager;
import android.os.Build;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.NetworkInterface;
import java.util.Enumeration;

/**
 * Zero-server Android Wi-Fi Direct + MulticastLock + IPv4 interface helper for APEX PASS P2P & LAN.
 */
public class ApexP2pBridge {
    private final ApexActivity activity;
    private WifiManager.MulticastLock multicastLock;
    private WifiP2pManager p2pManager;
    private WifiP2pManager.Channel p2pChannel;
    private boolean receiverRegistered = false;
    private boolean connectIssued = false;
    private boolean wifiP2pEnabled = true;

    public interface PeerCallback {
        void onConnected(String groupOwnerIp, boolean isGroupOwner);
        void onStatus(String msg);
    }

    private final PeerCallback callback;

    private final BroadcastReceiver p2pReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (intent == null) return;
            String action = intent.getAction();
            if (WifiP2pManager.WIFI_P2P_STATE_CHANGED_ACTION.equals(action)) {
                int state = intent.getIntExtra(WifiP2pManager.EXTRA_WIFI_STATE, -1);
                wifiP2pEnabled = (state == WifiP2pManager.WIFI_P2P_STATE_ENABLED);
                if (!wifiP2pEnabled) {
                    callback.onStatus("TURN ON WIFI FOR WFD");
                }
            } else if (WifiP2pManager.WIFI_P2P_PEERS_CHANGED_ACTION.equals(action)) {
                if (p2pManager != null && p2pChannel != null && hasWifiDirectPerm()) {
                    try {
                        p2pManager.requestPeers(p2pChannel, (WifiP2pDeviceList peers) -> {
                            if (connectIssued || peers == null || peers.getDeviceList().isEmpty()) return;
                            for (WifiP2pDevice dev : peers.getDeviceList()) {
                                connectIssued = true;
                                WifiP2pConfig cfg = new WifiP2pConfig();
                                cfg.deviceAddress = dev.deviceAddress;
                                callback.onStatus("P2P PAIR " + (dev.deviceName != null ? dev.deviceName : "PEER"));
                                try {
                                    p2pManager.connect(p2pChannel, cfg, new WifiP2pManager.ActionListener() {
                                        @Override public void onSuccess() {}
                                        @Override public void onFailure(int reason) {
                                            connectIssued = false;
                                            callback.onStatus(formatWfdError("PAIR", reason));
                                        }
                                    });
                                } catch (SecurityException se) {
                                    connectIssued = false;
                                    callback.onStatus("ALLOW WIFI DIRECT");
                                }
                                break;
                            }
                        });
                    } catch (SecurityException ignored) {
                        callback.onStatus("ALLOW WIFI DIRECT");
                    }
                }
            } else if (WifiP2pManager.WIFI_P2P_CONNECTION_CHANGED_ACTION.equals(action)) {
                if (p2pManager != null && p2pChannel != null) {
                    try {
                        p2pManager.requestConnectionInfo(p2pChannel, (WifiP2pInfo info) -> {
                            if (info != null && info.groupFormed && info.groupOwnerAddress != null) {
                                String ip = info.groupOwnerAddress.getHostAddress();
                                if (ip != null && !ip.isEmpty()) {
                                    callback.onConnected(ip, info.isGroupOwner);
                                }
                            }
                        });
                    } catch (Throwable ignored) {}
                }
            }
        }
    };

    private static String formatWfdError(String tag, int reason) {
        if (reason == WifiP2pManager.P2P_UNSUPPORTED) return "WFD UNSUPPORTED";
        if (reason == WifiP2pManager.BUSY) return "WFD BUSY - RETRY";
        return "WFD " + tag + " ERR (WIFI/LOC)";
    }

    public ApexP2pBridge(ApexActivity activity, PeerCallback callback) {
        this.activity = activity;
        this.callback = callback;
        try {
            WifiManager wm = (WifiManager) activity.getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            if (wm != null) {
                multicastLock = wm.createMulticastLock("apex_pass_lan");
                multicastLock.setReferenceCounted(false);
            }
            p2pManager = (WifiP2pManager) activity.getSystemService(Context.WIFI_P2P_SERVICE);
            if (p2pManager != null) {
                p2pChannel = p2pManager.initialize(activity, activity.getMainLooper(), null);
            }
        } catch (Throwable ignored) {}
    }

    public void setMulticastHeld(boolean hold) {
        try {
            if (multicastLock == null) return;
            if (hold && !multicastLock.isHeld()) multicastLock.acquire();
            else if (!hold && multicastLock.isHeld()) multicastLock.release();
        } catch (Throwable ignored) {}
    }

    public boolean hasWifiDirectPerm() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            return activity.checkSelfPermission(Manifest.permission.NEARBY_WIFI_DEVICES) == PackageManager.PERMISSION_GRANTED;
        }
        return activity.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED;
    }

    public void startWifiDirectDiscovery() {
        connectIssued = false;
        if (!hasWifiDirectPerm()) {
            String perm = (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU)
                ? Manifest.permission.NEARBY_WIFI_DEVICES
                : Manifest.permission.ACCESS_FINE_LOCATION;
            activity.requestPermissions(new String[]{perm}, 4108);
            callback.onStatus("ALLOW WIFI DIRECT");
            return;
        }
        if (p2pManager == null || p2pChannel == null) {
            callback.onStatus("WIFI DIRECT N/A");
            return;
        }
        if (!receiverRegistered) {
            IntentFilter f = new IntentFilter();
            f.addAction(WifiP2pManager.WIFI_P2P_STATE_CHANGED_ACTION);
            f.addAction(WifiP2pManager.WIFI_P2P_PEERS_CHANGED_ACTION);
            f.addAction(WifiP2pManager.WIFI_P2P_CONNECTION_CHANGED_ACTION);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                activity.registerReceiver(p2pReceiver, f, Context.RECEIVER_NOT_EXPORTED);
            } else {
                activity.registerReceiver(p2pReceiver, f);
            }
            receiverRegistered = true;
        }
        if (!wifiP2pEnabled) {
            callback.onStatus("TURN ON WIFI FOR WFD");
            return;
        }
        // If already paired in a Wi-Fi Direct group, connect right away without waiting for re-discovery
        try {
            p2pManager.requestConnectionInfo(p2pChannel, (WifiP2pInfo info) -> {
                if (info != null && info.groupFormed && info.groupOwnerAddress != null) {
                    String ip = info.groupOwnerAddress.getHostAddress();
                    if (ip != null && !ip.isEmpty()) {
                        callback.onConnected(ip, info.isGroupOwner);
                    }
                }
            });
            p2pManager.discoverPeers(p2pChannel, new WifiP2pManager.ActionListener() {
                @Override public void onSuccess() { callback.onStatus("WIFI DIRECT SCAN"); }
                @Override public void onFailure(int r) { callback.onStatus(formatWfdError("SCAN", r)); }
            });
        } catch (SecurityException se) {
            callback.onStatus("ALLOW WIFI DIRECT");
        } catch (Throwable t) {
            callback.onStatus("WFD UNAVAILABLE");
        }
    }

    public String getLocalIpv4() {
        String best = "";
        int bestScore = -1;
        try {
            Enumeration<NetworkInterface> ifaces = NetworkInterface.getNetworkInterfaces();
            while (ifaces != null && ifaces.hasMoreElements()) {
                NetworkInterface nif = ifaces.nextElement();
                if (!nif.isUp() || nif.isLoopback()) continue;
                String name = nif.getName() != null ? nif.getName() : "";
                Enumeration<InetAddress> addrs = nif.getInetAddresses();
                while (addrs.hasMoreElements()) {
                    InetAddress addr = addrs.nextElement();
                    if (!(addr instanceof Inet4Address) || addr.isLoopbackAddress()) continue;
                    String ip = addr.getHostAddress();
                    if (ip == null || ip.startsWith("127.")) continue;
                    int score = 10;
                    if (ip.startsWith("192.168.49.") || name.startsWith("p2p")) score = 50;
                    else if (name.startsWith("swlan") || name.startsWith("ap") || name.startsWith("rndis")) score = 40;
                    else if (name.startsWith("wlan") || name.startsWith("wlp")) score = 30;
                    else if (name.startsWith("eth") || name.startsWith("en")) score = 20;
                    else if (name.startsWith("rmnet") || name.startsWith("ccmni") || name.startsWith("tun")) score = 5;
                    if (score > bestScore) { bestScore = score; best = ip; }
                }
            }
        } catch (Throwable ignored) {}
        return best;
    }

    public void copyText(String text) {
        try {
            ClipboardManager cm = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
            if (cm != null) cm.setPrimaryClip(ClipData.newPlainText("APEX P2P", text));
        } catch (Throwable ignored) {}
    }

    public String readClipboardText() {
        try {
            ClipboardManager cm = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
            if (cm != null && cm.hasPrimaryClip() && cm.getPrimaryClip() != null && cm.getPrimaryClip().getItemCount() > 0) {
                CharSequence cs = cm.getPrimaryClip().getItemAt(0).coerceToText(activity);
                return cs != null ? cs.toString() : "";
            }
        } catch (Throwable ignored) {}
        return "";
    }

    public void destroy() {
        setMulticastHeld(false);
        try {
            if (receiverRegistered) {
                activity.unregisterReceiver(p2pReceiver);
                receiverRegistered = false;
            }
        } catch (Throwable ignored) {}
    }
}
