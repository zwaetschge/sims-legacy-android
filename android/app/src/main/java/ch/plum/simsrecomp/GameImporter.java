package ch.plum.simsrecomp;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/**
 * On-device BYOC importer and save manager for The Sims Legacy Collection.
 * Supports:
 *   1. Android SAF folder tree (fail-fast validation before copying multi-GB data)
 *   2. ZIP / ZIP64 archives (streaming ZipInputStream, normalizes nested root folders)
 *   3. Direct copy to internal or SD-card Android/data/ch.plum.simsrecomp/files/game/
 *   4. Accessible saves in Android/media/ch.plum.simsrecomp/ (with .nomedia) + ZIP backup/restore.
 */
final class GameImporter {
    interface Progress {
        void onUpdate(String message);
    }

    private static final String[] REQUIRED_FILES = { "Sims.exe", "gimex.dll", "ijl10.dll" };
    private static final String[] REQUIRED_DIRS = { "GameData", "UIGraphics" };
    private static final Set<String> KNOWN_SUBFOLDERS = new HashSet<>(Arrays.asList(
            "gamedata", "uigraphics", "userdata", "sounddata", "music", "downloads",
            "expansionshared", "expansionpack", "expansionpack2", "expansionpack3",
            "expansionpack4", "expansionpack5", "expansionpack6", "expansionpack7"
    ));

    /** Locate a valid game installation across internal storage and external SD cards. */
    static File findInstalledGameDir(Context ctx) {
        File[] extDirs = ctx.getExternalFilesDirs(null);
        List<File> candidates = new ArrayList<>();
        if (extDirs != null) {
            for (File d : extDirs) {
                if (d == null) continue;
                candidates.add(new File(d, "game"));
                candidates.add(new File(d, "The Sims Legacy Collection"));
                candidates.add(d);
            }
        }
        candidates.add(new File(ctx.getFilesDir(), "game"));
        for (File c : candidates) {
            if (isValidGameDir(c)) return c;
        }
        return null;
    }

    static File defaultInstallDir(Context ctx) {
        File ext = ctx.getExternalFilesDir(null);
        File base = ext != null ? ext : ctx.getFilesDir();
        return new File(base, "game");
    }

    /** User-accessible runtime & save directory (prefers Android/media/<pkg>/ + .nomedia). */
    @SuppressWarnings("deprecation")
    static File userDataDir(Context ctx) {
        File[] media = ctx.getExternalMediaDirs();
        File root = (media != null && media.length > 0 && media[0] != null)
                ? media[0]
                : (ctx.getExternalFilesDir(null) != null ? ctx.getExternalFilesDir(null) : ctx.getFilesDir());
        root.mkdirs();
        File nomedia = new File(root, ".nomedia");
        if (!nomedia.exists()) {
            try { nomedia.createNewFile(); } catch (Exception ignored) { }
        }
        return root;
    }

    static File savesDir(Context ctx) {
        return new File(userDataDir(ctx), "Users/Player/Saved Games/Electronic Arts/The Sims 25");
    }

    static File tempDir(Context ctx) {
        File f = new File(ctx.getCacheDir(), "sims_temp");
        f.mkdirs();
        return f;
    }

    static File findCaseInsensitive(File dir, String name) {
        if (dir == null || !dir.isDirectory()) return null;
        File direct = new File(dir, name);
        if (direct.exists()) return direct;
        File[] list = dir.listFiles();
        if (list == null) return null;
        for (File f : list) {
            if (f.getName().equalsIgnoreCase(name)) return f;
        }
        return null;
    }

    static boolean isValidGameDir(File dir) {
        if (dir == null || !dir.isDirectory()) return false;
        for (String f : REQUIRED_FILES) {
            File found = findCaseInsensitive(dir, f);
            if (found == null || !found.isFile() || found.length() < 16384) return false;
        }
        for (String d : REQUIRED_DIRS) {
            File found = findCaseInsensitive(dir, d);
            if (found == null || !found.isDirectory()) return false;
        }
        return true;
    }

    private static final class DocEntry {
        final String docId;
        final String relPath;
        final boolean isDir;
        DocEntry(String docId, String relPath, boolean isDir) {
            this.docId = docId; this.relPath = relPath; this.isDir = isDir;
        }
    }

    /** Import an extracted PC game folder selected via SAF ACTION_OPEN_DOCUMENT_TREE. */
    static File importFolder(Context ctx, Uri treeUri, Progress cb) throws Exception {
        cb.onUpdate(S.t(R.string.imp_checking));
        ContentResolver cr = ctx.getContentResolver();
        String rootId = DocumentsContract.getTreeDocumentId(treeUri);

        // Fail-fast validation of root entries before copying multi-GB data
        List<DocEntry> top = listChildren(cr, treeUri, rootId, "");
        String rootName = rootId.contains("/") ? rootId.substring(rootId.lastIndexOf('/') + 1)
                : (rootId.contains(":") ? rootId.substring(rootId.lastIndexOf(':') + 1) : rootId);

        // Allow one level of wrapping directory (e.g. user picked parent containing "The Sims Legacy Collection")
        String effectiveRootId = rootId;
        Set<String> topNames = new HashSet<>();
        for (DocEntry e : top) topNames.add(e.relPath.toLowerCase(Locale.ROOT));
        if (!topNames.contains("sims.exe")) {
            if (KNOWN_SUBFOLDERS.contains(rootName.toLowerCase(Locale.ROOT))) {
                throw new Exception(S.t(R.string.imp_err_subfolder, rootName));
            }
            for (DocEntry e : top) {
                if (!e.isDir) continue;
                List<DocEntry> sub = listChildren(cr, treeUri, e.docId, "");
                for (DocEntry se : sub) {
                    if ("sims.exe".equalsIgnoreCase(se.relPath)) {
                        effectiveRootId = e.docId;
                        top = sub;
                        topNames.clear();
                        for (DocEntry s2 : sub) topNames.add(s2.relPath.toLowerCase(Locale.ROOT));
                        break;
                    }
                }
                if (topNames.contains("sims.exe")) break;
            }
        }
        for (String req : REQUIRED_FILES) {
            if (!topNames.contains(req.toLowerCase(Locale.ROOT))) {
                throw new Exception(S.t(R.string.imp_err_missing, req));
            }
        }
        for (String req : REQUIRED_DIRS) {
            if (!topNames.contains(req.toLowerCase(Locale.ROOT))) {
                throw new Exception(S.t(R.string.imp_err_missing, req + "/"));
            }
        }

        // Collect all files to copy
        List<DocEntry> files = new ArrayList<>();
        collectRecursive(cr, treeUri, effectiveRootId, "", files);

        File target = defaultInstallDir(ctx);
        File staging = new File(target.getParentFile(), ".game_staging_" + System.currentTimeMillis());
        staging.mkdirs();
        try {
            byte[] buf = new byte[128 * 1024];
            int total = files.size();
            int idx = 0;
            for (DocEntry e : files) {
                idx++;
                if (idx == 1 || (idx % 20) == 0 || idx == total) {
                    cb.onUpdate(S.t(R.string.imp_copying, idx, total, e.relPath));
                }
                File out = new File(staging, e.relPath);
                File parent = out.getParentFile();
                if (parent != null) parent.mkdirs();
                Uri docUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, e.docId);
                try (InputStream in = cr.openInputStream(docUri);
                     FileOutputStream fos = new FileOutputStream(out)) {
                    if (in == null) continue;
                    int n;
                    while ((n = in.read(buf)) > 0) fos.write(buf, 0, n);
                }
            }
            if (!isValidGameDir(staging)) {
                throw new Exception(S.t(R.string.imp_err_missing, "Sims.exe"));
            }
            swapStaging(staging, target);
            cb.onUpdate(S.t(R.string.imp_done));
            return target;
        } finally {
            if (staging.exists()) deleteRec(staging);
        }
    }

    /** Import a ZIP / ZIP64 archive containing The Sims Legacy Collection. */
    static File importZip(Context ctx, Uri zipUri, Progress cb) throws Exception {
        cb.onUpdate(S.t(R.string.imp_checking));
        ContentResolver cr = ctx.getContentResolver();
        File target = defaultInstallDir(ctx);
        File staging = new File(target.getParentFile(), ".game_zip_staging_" + System.currentTimeMillis());
        staging.mkdirs();
        try {
            byte[] buf = new byte[128 * 1024];
            int count = 0;
            try (InputStream raw = cr.openInputStream(zipUri);
                 BufferedInputStream bis = new BufferedInputStream(raw, 128 * 1024);
                 ZipInputStream zis = new ZipInputStream(bis)) {
                if (raw == null) throw new Exception("cannot open archive");
                ZipEntry ze;
                while ((ze = zis.getNextEntry()) != null) {
                    String name = ze.getName().replace('\\', '/');
                    while (name.startsWith("/")) name = name.substring(1);
                    if (name.isEmpty() || name.contains("..")) continue;
                    File out = new File(staging, name);
                    if (ze.isDirectory()) {
                        out.mkdirs();
                        continue;
                    }
                    File parent = out.getParentFile();
                    if (parent != null) parent.mkdirs();
                    count++;
                    if (count == 1 || (count % 25) == 0) {
                        cb.onUpdate(S.t(R.string.imp_extracting, count, name));
                    }
                    try (FileOutputStream fos = new FileOutputStream(out)) {
                        int n;
                        while ((n = zis.read(buf)) > 0) fos.write(buf, 0, n);
                    }
                }
            }

            // Normalize nested root folder if the ZIP wrapped files inside a top folder
            File effective = findNestedRoot(staging);
            if (effective == null || !isValidGameDir(effective)) {
                throw new Exception(S.t(R.string.imp_err_missing, "Sims.exe / GameData / UIGraphics"));
            }
            swapStaging(effective, target);
            cb.onUpdate(S.t(R.string.imp_done));
            return target;
        } finally {
            if (staging.exists()) deleteRec(staging);
        }
    }

    private static File findNestedRoot(File dir) {
        if (isValidGameDir(dir)) return dir;
        File[] ch = dir.listFiles();
        if (ch != null) {
            for (File c : ch) {
                if (c.isDirectory() && isValidGameDir(c)) return c;
            }
        }
        return null;
    }

    private static void swapStaging(File src, File dst) {
        if (dst.exists()) deleteRec(dst);
        File parent = dst.getParentFile();
        if (parent != null) parent.mkdirs();
        if (!src.renameTo(dst)) {
            copyDirRec(src, dst);
            deleteRec(src);
        }
    }

    private static void copyDirRec(File src, File dst) {
        if (src.isDirectory()) {
            dst.mkdirs();
            File[] ch = src.listFiles();
            if (ch != null) for (File c : ch) copyDirRec(c, new File(dst, c.getName()));
        } else {
            byte[] buf = new byte[65536];
            try (FileInputStream in = new FileInputStream(src); FileOutputStream out = new FileOutputStream(dst)) {
                int n;
                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            } catch (Exception ignored) { }
        }
    }

    private static List<DocEntry> listChildren(ContentResolver cr, Uri treeUri, String parentDocId, String prefix) {
        List<DocEntry> out = new ArrayList<>();
        Uri childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentDocId);
        String[] proj = {
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE
        };
        try (Cursor c = cr.query(childrenUri, proj, null, null, null)) {
            if (c == null) return out;
            while (c.moveToNext()) {
                String id = c.getString(0);
                String name = c.getString(1);
                String mime = c.getString(2);
                if (name == null || name.isEmpty() || name.contains("..")) continue;
                boolean isDir = DocumentsContract.Document.MIME_TYPE_DIR.equals(mime);
                String rel = prefix.isEmpty() ? name : (prefix + "/" + name);
                out.add(new DocEntry(id, rel, isDir));
            }
        }
        return out;
    }

    private static void collectRecursive(ContentResolver cr, Uri treeUri, String parentDocId, String prefix, List<DocEntry> files) {
        for (DocEntry e : listChildren(cr, treeUri, parentDocId, prefix)) {
            if (e.isDir) {
                collectRecursive(cr, treeUri, e.docId, e.relPath, files);
            } else {
                files.add(e);
            }
        }
    }

    /** Export UserData* saved neighborhoods into a portable .zip via SAF. */
    static boolean exportSavesZip(Context ctx, Uri destUri) throws Exception {
        File sd = savesDir(ctx);
        if (!sd.isDirectory()) return false;
        File[] list = sd.listFiles();
        if (list == null || list.length == 0) return false;
        try (OutputStream raw = ctx.getContentResolver().openOutputStream(destUri);
             ZipOutputStream zos = new ZipOutputStream(raw)) {
            if (raw == null) throw new Exception("cannot open output");
            byte[] buf = new byte[65536];
            zipDirRec(sd, "", zos, buf);
        }
        return true;
    }

    private static void zipDirRec(File dir, String prefix, ZipOutputStream zos, byte[] buf) throws Exception {
        File[] ch = dir.listFiles();
        if (ch == null) return;
        for (File f : ch) {
            String rel = prefix.isEmpty() ? f.getName() : (prefix + "/" + f.getName());
            if (f.isDirectory()) {
                zipDirRec(f, rel, zos, buf);
            } else {
                zos.putNextEntry(new ZipEntry(rel));
                try (FileInputStream in = new FileInputStream(f)) {
                    int n;
                    while ((n = in.read(buf)) > 0) zos.write(buf, 0, n);
                }
                zos.closeEntry();
            }
        }
    }

    /** Import UserData* saved neighborhoods from a .zip backup via SAF (with automatic backup). */
    static void importSavesZip(Context ctx, Uri zipUri) throws Exception {
        File sd = savesDir(ctx);
        File staging = new File(userDataDir(ctx), ".saves_staging_" + System.currentTimeMillis());
        staging.mkdirs();
        try {
            boolean foundValid = false;
            byte[] buf = new byte[65536];
            try (InputStream raw = ctx.getContentResolver().openInputStream(zipUri);
                 ZipInputStream zis = new ZipInputStream(raw)) {
                if (raw == null) throw new Exception("cannot open zip");
                ZipEntry ze;
                while ((ze = zis.getNextEntry()) != null) {
                    String name = ze.getName().replace('\\', '/');
                    while (name.startsWith("/")) name = name.substring(1);
                    if (name.isEmpty() || name.contains("..")) continue;
                    String low = name.toLowerCase(Locale.ROOT);
                    if (low.contains("userdata") || low.endsWith(".iff")) foundValid = true;
                    File out = new File(staging, name);
                    if (ze.isDirectory()) { out.mkdirs(); continue; }
                    File p = out.getParentFile();
                    if (p != null) p.mkdirs();
                    try (FileOutputStream fos = new FileOutputStream(out)) {
                        int n;
                        while ((n = zis.read(buf)) > 0) fos.write(buf, 0, n);
                    }
                }
            }
            if (!foundValid) throw new Exception("archive does not contain Sims UserData/.iff files");
            if (sd.isDirectory()) {
                File bak = new File(sd.getParentFile(), "The Sims 25.backup");
                if (bak.exists()) deleteRec(bak);
                sd.renameTo(bak);
            }
            sd.getParentFile().mkdirs();
            swapStaging(staging, sd);
        } finally {
            if (staging.exists()) deleteRec(staging);
        }
    }

    static long dirSizeBytes(File f) {
        if (f == null || !f.exists()) return 0;
        if (f.isFile()) return f.length();
        long sum = 0;
        File[] ch = f.listFiles();
        if (ch != null) for (File c : ch) sum += dirSizeBytes(c);
        return sum;
    }

    static void deleteRec(File f) {
        if (f == null || !f.exists()) return;
        File[] ch = f.listFiles();
        if (ch != null) for (File c : ch) deleteRec(c);
        f.delete();
    }
}
