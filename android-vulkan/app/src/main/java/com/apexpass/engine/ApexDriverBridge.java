package com.apexpass.engine;

import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.MediaStore;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Handles universal custom Vulkan driver.zip extraction (AdrenoTools / Turnip / PanVK-Kbase /
 * Xclipse RADV / any ICD .zip — zero GPU vendor gatekeeping) and MediaStore Pictures gallery saving
 * for normal & path-traced screenshots.
 */
public class ApexDriverBridge {
    private static String sanitizeId(String raw) {
        if (raw == null || raw.isEmpty()) return "custom_driver";
        String base = raw.replaceAll("(?i)\\.zip$", "");
        String clean = base.replaceAll("[^a-zA-Z0-9._-]", "_");
        if (clean.length() > 48) clean = clean.substring(0, 48);
        return clean.isEmpty() ? "custom_driver" : clean;
    }

    public static String extractDriverZip(Context ctx, Uri uri, String displayName) {
        String id = sanitizeId(displayName);
        File root = new File(ctx.getFilesDir(), "custom_drivers");
        File dest = new File(root, id);
        if (!dest.exists() && !dest.mkdirs()) return null;

        int extractedSo = 0;
        String firstSoName = "";
        boolean hasMeta = false;
        byte[] buf = new byte[32768];
        try (InputStream is = ctx.getContentResolver().openInputStream(uri);
             ZipInputStream zis = new ZipInputStream(is)) {
            if (is == null) return null;
            ZipEntry entry;
            while ((entry = zis.getNextEntry()) != null) {
                if (entry.isDirectory()) { zis.closeEntry(); continue; }
                String name = entry.getName();
                // Protect against zip-slip path traversal
                String leaf = new File(name).getName();
                if (leaf.isEmpty() || leaf.equals(".") || leaf.equals("..")) {
                    zis.closeEntry();
                    continue;
                }
                if (leaf.equalsIgnoreCase("meta.json") || leaf.toLowerCase().endsWith(".so")) {
                    File outFile = new File(dest, leaf);
                    try (FileOutputStream fos = new FileOutputStream(outFile)) {
                        int n;
                        while ((n = zis.read(buf)) != -1) {
                            fos.write(buf, 0, n);
                        }
                    }
                    if (leaf.equalsIgnoreCase("meta.json")) {
                        hasMeta = true;
                    } else {
                        outFile.setReadable(true, true);
                        outFile.setExecutable(true, true);
                        extractedSo++;
                        if (firstSoName.isEmpty() || leaf.toLowerCase().contains("vulkan")) {
                            firstSoName = leaf;
                        }
                    }
                }
                zis.closeEntry();
            }
        } catch (Throwable t) {
            return null;
        }
        if (extractedSo == 0) return null;
        // Generate minimal meta.json if a raw driver zip omits it
        if (!hasMeta) {
            try (FileOutputStream fos = new FileOutputStream(new File(dest, "meta.json"))) {
                String json = "{\"name\":\"" + id + "\",\"libraryName\":\"" + firstSoName + "\",\"author\":\"Custom\"}";
                fos.write(json.getBytes(StandardCharsets.UTF_8));
            } catch (Throwable ignored) {}
        }
        return id;
    }

    public static boolean saveScreenshotToGallery(Context ctx, byte[] pngBytes, String fileName) {
        if (pngBytes == null || pngBytes.length == 0) return false;
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                ContentResolver cr = ctx.getContentResolver();
                ContentValues cv = new ContentValues();
                cv.put(MediaStore.Images.Media.DISPLAY_NAME, fileName);
                cv.put(MediaStore.Images.Media.MIME_TYPE, "image/png");
                cv.put(MediaStore.Images.Media.RELATIVE_PATH, Environment.DIRECTORY_PICTURES + "/APEX_PASS");
                cv.put(MediaStore.Images.Media.IS_PENDING, 1);
                Uri uri = cr.insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, cv);
                if (uri == null) return false;
                try (OutputStream os = cr.openOutputStream(uri)) {
                    if (os == null) return false;
                    os.write(pngBytes);
                }
                cv.clear();
                cv.put(MediaStore.Images.Media.IS_PENDING, 0);
                cr.update(uri, cv, null, null);
                return true;
            } else {
                File dir = new File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_PICTURES), "APEX_PASS");
                if (!dir.exists() && !dir.mkdirs()) return false;
                File out = new File(dir, fileName);
                try (FileOutputStream fos = new FileOutputStream(out)) {
                    fos.write(pngBytes);
                }
                return true;
            }
        } catch (Throwable t) {
            return false;
        }
    }
}
