package ch.plum.simsrecomp;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Clean-room EN/DE launcher for The Sims Legacy Collection on Android.
 * Features:
 *   - BYOC import via SAF Folder, ZIP/ZIP64 archive, or direct SD-card copy
 *   - Resolution (720p/900p/1080p/Native), FPS Cap (60/30/Uncapped)
 *   - Vulkan Driver selector (Auto / Bundled Turnip / System / Custom .zip/.so import)
 *   - Accessible saves in Android/media/ch.plum.simsrecomp/ + Save Export/Import (.zip)
 *   - Clear JIT Cache + 1-Tap Copy Log + Export Log (GitHub) via SAF ACTION_CREATE_DOCUMENT
 */
public final class LauncherActivity extends Activity {
    private static final int REQ_IMPORT_FOLDER = 101;
    private static final int REQ_IMPORT_ZIP = 102;
    private static final int REQ_IMPORT_DRIVER = 103;
    private static final int REQ_EXPORT_LOG = 104;
    private static final int REQ_EXPORT_SAVES = 105;
    private static final int REQ_IMPORT_SAVES = 106;

    private final ExecutorService bg = Executors.newSingleThreadExecutor();
    private SharedPreferences prefs;

    private TextView statusView;
    private TextView progressView;
    private Button btnPlay;
    private Button btnImportFolder, btnImportZip, btnRescan;
    private Button btnClearCache, btnRemoveDriver;
    private Spinner spRes, spFps, spDriver;

    private final List<String> driverKeys = new ArrayList<>();
    private final List<String> driverLabels = new ArrayList<>();
    private boolean spinnerReady = false;
    private volatile File installedGameDir;
    private volatile boolean busy = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        S.init(this);
        prefs = getSharedPreferences("sims_prefs", MODE_PRIVATE);

        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(0xFF0B1220);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int p = dp(16);
        root.setPadding(p, dp(24), p, dp(32));

        // Header
        TextView title = new TextView(this);
        title.setText(S.t(R.string.app_name));
        title.setTextColor(0xFF34D399);
        title.setTextSize(26f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        TextView sub = new TextView(this);
        sub.setText(S.t(R.string.subtitle) + " · v" + appVersionName());
        sub.setTextColor(0xFF94A3B8);
        sub.setTextSize(13f);
        sub.setPadding(0, dp(2), 0, dp(16));
        root.addView(sub);

        // Play & Status card
        LinearLayout playCard = makeCard();
        statusView = makeBodyText(S.t(R.string.status_scanning), 0xFFE2E8F0);
        playCard.addView(statusView);

        progressView = makeBodyText("", 0xFF34D399);
        progressView.setVisibility(View.GONE);
        playCard.addView(progressView);

        btnPlay = makePrimaryButton(S.t(R.string.btn_play), 0xFF10B981);
        btnPlay.setEnabled(false);
        btnPlay.setOnClickListener(v -> launchGame());
        playCard.addView(btnPlay);
        root.addView(playCard);

        // Game Files (BYOC) card
        LinearLayout impCard = makeCard();
        impCard.addView(makeSectionTitle(S.t(R.string.sec_game_files)));
        impCard.addView(makeBodyText(S.t(R.string.hint_game_files), 0xFF94A3B8));

        LinearLayout impRow = makeRow();
        btnImportFolder = makeSecondaryButton(S.t(R.string.btn_import_folder));
        btnImportFolder.setOnClickListener(v -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            startActivityForResult(i, REQ_IMPORT_FOLDER);
        });
        btnImportZip = makeSecondaryButton(S.t(R.string.btn_import_zip));
        btnImportZip.setOnClickListener(v -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("application/zip");
            i.putExtra(Intent.EXTRA_MIME_TYPES, new String[] { "application/zip", "application/octet-stream", "*/*" });
            startActivityForResult(i, REQ_IMPORT_ZIP);
        });
        impRow.addView(btnImportFolder, rowWeight());
        impRow.addView(spacer(8));
        impRow.addView(btnImportZip, rowWeight());
        impCard.addView(impRow);

        btnRescan = makeSecondaryButton(S.t(R.string.btn_rescan));
        btnRescan.setOnClickListener(v -> rescanAsync());
        impCard.addView(btnRescan);
        root.addView(impCard);

        // Graphics & Vulkan Driver card
        LinearLayout setCard = makeCard();
        setCard.addView(makeSectionTitle(S.t(R.string.sec_settings)));

        setCard.addView(makeLabel(S.t(R.string.lbl_resolution)));
        spRes = makeSpinner(new String[] {
                S.t(R.string.res_720p), S.t(R.string.res_900p),
                S.t(R.string.res_1080p), S.t(R.string.res_native)
        });
        spRes.setSelection(resToIndex(prefs.getInt("resHeight", 720)));
        spRes.setOnItemSelectedListener(onSelect(pos -> prefs.edit().putInt("resHeight", indexToRes(pos)).apply()));
        setCard.addView(spRes);

        setCard.addView(makeLabel(S.t(R.string.lbl_fps)));
        spFps = makeSpinner(new String[] {
                S.t(R.string.fps_60), S.t(R.string.fps_30), S.t(R.string.fps_uncapped)
        });
        spFps.setSelection(fpsToIndex(prefs.getInt("maxFps", 60)));
        spFps.setOnItemSelectedListener(onSelect(pos -> prefs.edit().putInt("maxFps", indexToFps(pos)).apply()));
        setCard.addView(spFps);

        setCard.addView(makeLabel(S.t(R.string.lbl_driver)));
        spDriver = new Spinner(this);
        styleSpinner(spDriver);
        setCard.addView(spDriver);

        LinearLayout drvRow = makeRow();
        Button btnImportDrv = makeSecondaryButton(S.t(R.string.btn_import_driver));
        btnImportDrv.setOnClickListener(v -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            startActivityForResult(i, REQ_IMPORT_DRIVER);
        });
        btnRemoveDriver = makeSecondaryButton(S.t(R.string.btn_remove_driver));
        btnRemoveDriver.setOnClickListener(v -> removeSelectedDriver());
        drvRow.addView(btnImportDrv, rowWeight());
        drvRow.addView(spacer(8));
        drvRow.addView(btnRemoveDriver, rowWeight());
        setCard.addView(drvRow);
        root.addView(setCard);

        // Saves card
        LinearLayout saveCard = makeCard();
        saveCard.addView(makeSectionTitle(S.t(R.string.sec_saves)));
        saveCard.addView(makeBodyText(S.t(R.string.hint_saves, GameImporter.savesDir(this).getAbsolutePath()), 0xFF94A3B8));
        LinearLayout saveRow = makeRow();
        Button btnExpSaves = makeSecondaryButton(S.t(R.string.btn_export_saves));
        btnExpSaves.setOnClickListener(v -> {
            Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("application/zip");
            i.putExtra(Intent.EXTRA_TITLE, "sims-legacy-saves-" + timestamp() + ".zip");
            startActivityForResult(i, REQ_EXPORT_SAVES);
        });
        Button btnImpSaves = makeSecondaryButton(S.t(R.string.btn_import_saves));
        btnImpSaves.setOnClickListener(v -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            startActivityForResult(i, REQ_IMPORT_SAVES);
        });
        saveRow.addView(btnExpSaves, rowWeight());
        saveRow.addView(spacer(8));
        saveRow.addView(btnImpSaves, rowWeight());
        saveCard.addView(saveRow);
        root.addView(saveCard);

        // Cache & Diagnostics card
        LinearLayout diagCard = makeCard();
        diagCard.addView(makeSectionTitle(S.t(R.string.sec_diag)));

        btnClearCache = makeSecondaryButton(S.t(R.string.btn_clear_cache, 0.0f));
        btnClearCache.setOnClickListener(v -> clearJitCache());
        diagCard.addView(btnClearCache);

        LinearLayout logRow = makeRow();
        Button btnCopyLog = makeSecondaryButton(S.t(R.string.btn_copy_log));
        btnCopyLog.setOnClickListener(v -> copyLogToClipboard());
        Button btnExportLog = makeSecondaryButton(S.t(R.string.btn_export_log));
        btnExportLog.setOnClickListener(v -> {
            Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("text/plain");
            i.putExtra(Intent.EXTRA_TITLE, "sims-legacy-log-" + timestamp() + ".txt");
            startActivityForResult(i, REQ_EXPORT_LOG);
        });
        logRow.addView(btnCopyLog, rowWeight());
        logRow.addView(spacer(8));
        logRow.addView(btnExportLog, rowWeight());
        diagCard.addView(logRow);
        root.addView(diagCard);

        scroll.addView(root);
        setContentView(scroll);

        refreshDriverSpinner();
        spinnerReady = true;
        refreshCacheSize();
        rescanAsync();
    }

    @Override
    protected void onResume() {
        super.onResume();
        refreshCacheSize();
        if (!busy) rescanAsync();
    }

    @Override
    protected void onDestroy() {
        bg.shutdownNow();
        super.onDestroy();
    }

    private void setBusy(boolean b, String msg) {
        busy = b;
        runOnUiThread(() -> {
            btnPlay.setEnabled(!b && installedGameDir != null);
            btnImportFolder.setEnabled(!b);
            btnImportZip.setEnabled(!b);
            btnRescan.setEnabled(!b);
            if (msg != null && !msg.isEmpty()) {
                progressView.setText(msg);
                progressView.setVisibility(View.VISIBLE);
            } else if (!b) {
                progressView.setVisibility(View.GONE);
            }
        });
    }

    private void rescanAsync() {
        bg.execute(() -> {
            File found = GameImporter.findInstalledGameDir(this);
            installedGameDir = found;
            runOnUiThread(() -> {
                if (found != null) {
                    statusView.setText(S.t(R.string.status_ready, found.getAbsolutePath()));
                    statusView.setTextColor(0xFF34D399);
                    btnPlay.setEnabled(!busy);
                } else {
                    statusView.setText(S.t(R.string.status_missing));
                    statusView.setTextColor(0xFFFBBF24);
                    btnPlay.setEnabled(false);
                }
            });
        });
    }

    private void launchGame() {
        File gdir = installedGameDir;
        if (gdir == null) {
            toast(S.t(R.string.status_missing));
            return;
        }
        Intent i = new Intent(this, MainActivity.class);
        i.putExtra("gameDir", gdir.getAbsolutePath());
        i.putExtra("userDir", GameImporter.userDataDir(this).getAbsolutePath());
        i.putExtra("tempDir", GameImporter.tempDir(this).getAbsolutePath());
        i.putExtra("resHeight", prefs.getInt("resHeight", 720));
        i.putExtra("maxFps", prefs.getInt("maxFps", 60));

        VulkanDriverManager.CustomDriver custom = VulkanDriverManager.findSelected(this, prefs);
        if (custom != null) {
            i.putExtra("driverMode", "custom");
            i.putExtra("customDrvDir", custom.dirPath);
            i.putExtra("customDrvLib", custom.libName);
            i.putExtra("customDrvName", custom.name);
        } else {
            i.putExtra("driverMode", prefs.getString("driver", "auto"));
        }
        startActivity(i);
    }

    private void refreshDriverSpinner() {
        driverKeys.clear();
        driverLabels.clear();
        driverKeys.add("auto"); driverLabels.add(S.t(R.string.drv_auto));
        driverKeys.add("turnip"); driverLabels.add(S.t(R.string.drv_turnip));
        driverKeys.add("system"); driverLabels.add(S.t(R.string.drv_system));
        for (VulkanDriverManager.CustomDriver d : VulkanDriverManager.list(this)) {
            driverKeys.add("custom:" + d.id);
            driverLabels.add(S.t(R.string.drv_custom_prefix, d.name));
        }
        ArrayAdapter<String> ad = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, driverLabels);
        ad.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        spDriver.setAdapter(ad);

        String saved = prefs.getString("driver", "auto");
        int idx = driverKeys.indexOf(saved);
        if (idx < 0) {
            idx = 0;
            prefs.edit().putString("driver", "auto").apply();
        }
        spDriver.setSelection(idx);
        btnRemoveDriver.setVisibility(saved.startsWith("custom:") ? View.VISIBLE : View.GONE);
        spDriver.setOnItemSelectedListener(onSelect(pos -> {
            if (pos >= 0 && pos < driverKeys.size()) {
                String k = driverKeys.get(pos);
                prefs.edit().putString("driver", k).apply();
                btnRemoveDriver.setVisibility(k.startsWith("custom:") ? View.VISIBLE : View.GONE);
            }
        }));
    }

    private void removeSelectedDriver() {
        VulkanDriverManager.CustomDriver sel = VulkanDriverManager.findSelected(this, prefs);
        if (sel == null) return;
        VulkanDriverManager.remove(this, sel.id);
        prefs.edit().putString("driver", "auto").apply();
        refreshDriverSpinner();
        toast(S.t(R.string.drv_removed, sel.name));
    }

    private void refreshCacheSize() {
        bg.execute(() -> {
            File u = GameImporter.userDataDir(this);
            long bytes = 0;
            File[] list = u.listFiles();
            if (list != null) {
                for (File f : list) {
                    if (f.isFile() && f.getName().startsWith("acjit-") && f.getName().endsWith(".bin")) {
                        bytes += f.length();
                    }
                }
            }
            float mb = bytes / (1024f * 1024f);
            runOnUiThread(() -> btnClearCache.setText(S.t(R.string.btn_clear_cache, mb)));
        });
    }

    private void clearJitCache() {
        bg.execute(() -> {
            File u = GameImporter.userDataDir(this);
            int removed = 0;
            File[] list = u.listFiles();
            if (list != null) {
                for (File f : list) {
                    if (f.isFile() && f.getName().startsWith("acjit-") && f.getName().endsWith(".bin")) {
                        if (f.delete()) removed++;
                    }
                }
            }
            int count = removed;
            runOnUiThread(() -> {
                toast(S.t(R.string.cache_cleared, count));
                refreshCacheSize();
            });
        });
    }

    private String buildDiagnosticLog(int maxTailBytes) {
        File userDir = GameImporter.userDataDir(this);
        File logFile = new File(userDir, "simsrecomp.log");
        File errFile = new File(userDir, "stderr.log");
        File diagFile = new File(userDir, "last_diag.txt");
        File crashFile = new File(userDir, "last_crash.txt");

        if (!logFile.isFile() && !errFile.isFile() && !crashFile.isFile()) return null;

        StringBuilder sb = new StringBuilder();
        sb.append("=== The Sims Legacy Android Diagnostic Header ===\n");
        sb.append("APK: ").append(appVersionName()).append(" (code ").append(appVersionCode()).append(") | Mode: Lazy-JIT (acjit-v5)\n");
        sb.append("Device: ").append(Build.MANUFACTURER).append(" ").append(Build.MODEL)
                .append(" | Android ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
        sb.append("Settings: res=").append(prefs.getInt("resHeight", 720)).append("p")
                .append(", fps=").append(prefs.getInt("maxFps", 60))
                .append(", driver=").append(prefs.getString("driver", "auto")).append("\n");
        if (diagFile.isFile()) {
            sb.append(readTailFiltered(diagFile, 4096));
        }
        if (crashFile.isFile()) {
            sb.append("\n=== Last Crash ===\n");
            sb.append(readTailFiltered(crashFile, 16384));
        }
        if (logFile.isFile()) {
            sb.append("\n=== Runtime Log (simsrecomp.log) ===\n");
            sb.append(readTailFiltered(logFile, maxTailBytes));
        }
        if (errFile.isFile() && errFile.length() > 0) {
            sb.append("\n=== Native Stderr (stderr.log) ===\n");
            sb.append(readTailFiltered(errFile, 32768));
        }
        return sb.toString();
    }

    private static String readTailFiltered(File f, int maxBytes) {
        StringBuilder out = new StringBuilder();
        try (FileInputStream fis = new FileInputStream(f)) {
            long len = f.length();
            if (len > maxBytes) fis.skip(len - maxBytes);
            try (BufferedReader br = new BufferedReader(new InputStreamReader(fis, StandardCharsets.UTF_8))) {
                String line;
                int skippedSpam = 0;
                while ((line = br.readLine()) != null) {
                    // Collapse shutdown teardown spam so actual root errors stay readable
                    if (line.contains("VirtualFree") || line.contains("DeleteCriticalSection")) {
                        skippedSpam++;
                        continue;
                    }
                    out.append(line).append('\n');
                }
                if (skippedSpam > 0) {
                    out.append("... (").append(skippedSpam).append(" teardown lines omitted)\n");
                }
            }
        } catch (Exception e) {
            out.append("(read error: ").append(e.getMessage()).append(")\n");
        }
        return out.toString();
    }

    private void copyLogToClipboard() {
        bg.execute(() -> {
            String txt = buildDiagnosticLog(256 * 1024);
            runOnUiThread(() -> {
                if (txt == null) {
                    toast(S.t(R.string.log_empty));
                    return;
                }
                ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
                if (cm != null) cm.setPrimaryClip(ClipData.newPlainText("SimsLegacyLog", txt));
                toast(S.t(R.string.log_copied));
            });
        });
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (res != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();

        if (req == REQ_IMPORT_FOLDER) {
            setBusy(true, S.t(R.string.imp_checking));
            bg.execute(() -> {
                try {
                    File out = GameImporter.importFolder(this, uri, msg -> setBusy(true, msg));
                    installedGameDir = out;
                    setBusy(false, "");
                    runOnUiThread(() -> {
                        toast(S.t(R.string.imp_done));
                        rescanAsync();
                    });
                } catch (Exception e) {
                    setBusy(false, "");
                    runOnUiThread(() -> toast(S.t(R.string.imp_err_failed, e.getMessage())));
                }
            });
        } else if (req == REQ_IMPORT_ZIP) {
            setBusy(true, S.t(R.string.imp_checking));
            bg.execute(() -> {
                try {
                    File out = GameImporter.importZip(this, uri, msg -> setBusy(true, msg));
                    installedGameDir = out;
                    setBusy(false, "");
                    runOnUiThread(() -> {
                        toast(S.t(R.string.imp_done));
                        rescanAsync();
                    });
                } catch (Exception e) {
                    setBusy(false, "");
                    runOnUiThread(() -> toast(S.t(R.string.imp_err_failed, e.getMessage())));
                }
            });
        } else if (req == REQ_IMPORT_DRIVER) {
            bg.execute(() -> {
                try {
                    VulkanDriverManager.CustomDriver d = VulkanDriverManager.importUri(this, uri);
                    prefs.edit().putString("driver", "custom:" + d.id).apply();
                    runOnUiThread(() -> {
                        refreshDriverSpinner();
                        toast(S.t(R.string.drv_imported, d.name));
                    });
                } catch (Exception e) {
                    runOnUiThread(() -> toast(S.t(R.string.drv_import_failed, e.getMessage())));
                }
            });
        } else if (req == REQ_EXPORT_LOG) {
            bg.execute(() -> {
                try {
                    String txt = buildDiagnosticLog(2 * 1024 * 1024);
                    if (txt == null) {
                        runOnUiThread(() -> toast(S.t(R.string.log_empty)));
                        return;
                    }
                    try (OutputStream out = getContentResolver().openOutputStream(uri)) {
                        if (out == null) throw new Exception("cannot open output");
                        out.write(txt.getBytes(StandardCharsets.UTF_8));
                    }
                    runOnUiThread(() -> toast(S.t(R.string.log_exported)));
                } catch (Exception e) {
                    runOnUiThread(() -> toast(S.t(R.string.log_export_failed, e.getMessage())));
                }
            });
        } else if (req == REQ_EXPORT_SAVES) {
            bg.execute(() -> {
                try {
                    boolean ok = GameImporter.exportSavesZip(this, uri);
                    runOnUiThread(() -> toast(ok ? S.t(R.string.saves_exported) : S.t(R.string.saves_empty)));
                } catch (Exception e) {
                    runOnUiThread(() -> toast(S.t(R.string.saves_failed, e.getMessage())));
                }
            });
        } else if (req == REQ_IMPORT_SAVES) {
            bg.execute(() -> {
                try {
                    GameImporter.importSavesZip(this, uri);
                    runOnUiThread(() -> toast(S.t(R.string.saves_imported)));
                } catch (Exception e) {
                    runOnUiThread(() -> toast(S.t(R.string.saves_failed, e.getMessage())));
                }
            });
        }
    }

    // ---- UI helpers ----
    private LinearLayout makeCard() {
        LinearLayout ll = new LinearLayout(this);
        ll.setOrientation(LinearLayout.VERTICAL);
        int p = dp(14);
        ll.setPadding(p, p, p, p);
        GradientDrawable bgd = new GradientDrawable();
        bgd.setColor(0xFF131F33);
        bgd.setCornerRadius(dp(14));
        bgd.setStroke(dp(1), 0xFF1E3250);
        ll.setBackground(bgd);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(12);
        ll.setLayoutParams(lp);
        return ll;
    }

    private LinearLayout makeRow() {
        LinearLayout ll = new LinearLayout(this);
        ll.setOrientation(LinearLayout.HORIZONTAL);
        ll.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(8);
        ll.setLayoutParams(lp);
        return ll;
    }

    private LinearLayout.LayoutParams rowWeight() {
        return new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
    }

    private View spacer(int dpW) {
        View v = new View(this);
        v.setLayoutParams(new LinearLayout.LayoutParams(dp(dpW), 1));
        return v;
    }

    private TextView makeSectionTitle(String text) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextColor(0xFFF8FAFC);
        tv.setTextSize(16f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setPadding(0, 0, 0, dp(6));
        return tv;
    }

    private TextView makeLabel(String text) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextColor(0xFFCBD5E1);
        tv.setTextSize(13f);
        tv.setPadding(0, dp(8), 0, dp(4));
        return tv;
    }

    private TextView makeBodyText(String text, int color) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextColor(color);
        tv.setTextSize(13f);
        tv.setPadding(0, dp(2), 0, dp(6));
        return tv;
    }

    private Button makePrimaryButton(String text, int color) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextColor(0xFFFFFFFF);
        b.setTextSize(16f);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(10));
        b.setBackground(d);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(8);
        b.setLayoutParams(lp);
        return b;
    }

    private Button makeSecondaryButton(String text) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextColor(0xFFE2E8F0);
        b.setTextSize(13f);
        GradientDrawable d = new GradientDrawable();
        d.setColor(0xFF1E293B);
        d.setCornerRadius(dp(10));
        d.setStroke(dp(1), 0xFF334155);
        b.setBackground(d);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(6);
        b.setLayoutParams(lp);
        return b;
    }

    private Spinner makeSpinner(String[] items) {
        Spinner s = new Spinner(this);
        ArrayAdapter<String> ad = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, items);
        ad.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        s.setAdapter(ad);
        styleSpinner(s);
        return s;
    }

    private void styleSpinner(Spinner s) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(0xFF1E293B);
        d.setCornerRadius(dp(8));
        d.setStroke(dp(1), 0xFF334155);
        s.setBackground(d);
        s.setPadding(dp(8), dp(6), dp(8), dp(6));
    }

    private interface IntConsumer { void accept(int pos); }
    private AdapterView.OnItemSelectedListener onSelect(IntConsumer fn) {
        return new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
                if (spinnerReady) fn.accept(pos);
            }
            @Override public void onNothingSelected(AdapterView<?> p) { }
        };
    }

    private static int resToIndex(int h) { return h == 900 ? 1 : h == 1080 ? 2 : h == 0 ? 3 : 0; }
    private static int indexToRes(int i) { return i == 1 ? 900 : i == 2 ? 1080 : i == 3 ? 0 : 720; }
    private static int fpsToIndex(int f) { return f == 30 ? 1 : f == 0 ? 2 : 0; }
    private static int indexToFps(int i) { return i == 1 ? 30 : i == 2 ? 0 : 60; }

    private String appVersionName() {
        try {
            PackageInfo pi = getPackageManager().getPackageInfo(getPackageName(), 0);
            return pi.versionName != null ? pi.versionName : "0.1.0";
        } catch (Exception e) { return "0.1.0"; }
    }

    private long appVersionCode() {
        try {
            PackageInfo pi = getPackageManager().getPackageInfo(getPackageName(), 0);
            return pi.getLongVersionCode();
        } catch (Exception e) { return 1; }
    }

    private static String timestamp() {
        return new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date());
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    private void toast(String msg) {
        Toast.makeText(this, msg, Toast.LENGTH_LONG).show();
    }
}
