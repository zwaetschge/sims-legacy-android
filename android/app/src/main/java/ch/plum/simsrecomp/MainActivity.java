package ch.plum.simsrecomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.TextView;

import java.io.File;

/**
 * Isolated :game process Activity hosting the native Vulkan SurfaceView and Sims.exe runtime.
 * Exiting or swiping from Recents (onTaskRemoved) cleanly tears down the process so relaunching
 * never requires Force Stop.
 */
public final class MainActivity extends Activity implements SurfaceHolder.Callback {
    static {
        System.loadLibrary("simsrecomp");
    }

    static native void nativeStart(String exe, String game, String user, String temp);
    static native String nativeStatus();
    static native String nativeLogTail();
    static native void nativeSetSurface(Surface surface, int reqW, int reqH);
    static native int nativePresentCount();
    static native void nativeSetMaxFps(int fps);
    static native void nativeMouse(float nx, float ny, int buttons, int wheel);
    static native void nativeKey(int vk, boolean down);
    static native void nativeChar(int ch);
    static native void nativePause(boolean paused);
    static native void nativeSetEnv(String k, String v);
    static native boolean nativeIsLazyJit();
    static native long[] nativeJitStats();
    static native int nativeClearJitCache(String dir);
    static native void nativeRequestExit();

    private final Handler handler = new Handler(Looper.getMainLooper());
    private SurfaceView surfaceView;
    private SimsTouchOverlay touchOverlay;
    private TextView statusBanner;
    private EditText imeSink;
    private boolean imeGuard = false;
    private boolean started = false;
    private int targetHeight = 720;
    private int reqW = 0, reqH = 0;

    private final Runnable pollTask = new Runnable() {
        @Override
        public void run() {
            int p = nativePresentCount();
            if (p > 2) {
                statusBanner.setVisibility(View.GONE);
            } else {
                String st = nativeStatus();
                if (st != null && !st.isEmpty()) statusBanner.setText(st);
                handler.postDelayed(this, 250);
            }
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        S.init(this);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        Intent intent = getIntent();
        String gameDir = intent.getStringExtra("gameDir");
        String userDir = intent.getStringExtra("userDir");
        String tempDir = intent.getStringExtra("tempDir");
        String driverMode = intent.getStringExtra("driverMode");
        String customDrvDir = intent.getStringExtra("customDrvDir");
        String customDrvLib = intent.getStringExtra("customDrvLib");
        String customDrvName = intent.getStringExtra("customDrvName");
        targetHeight = intent.getIntExtra("resHeight", 720);
        int maxFps = intent.getIntExtra("maxFps", 60);

        if (gameDir == null || userDir == null || tempDir == null) {
            finish();
            return;
        }
        File exeFile = GameImporter.findCaseInsensitive(new File(gameDir), "Sims.exe");
        if (exeFile == null) {
            finish();
            return;
        }

        // Configure Vulkan driver and runtime env BEFORE nativeStart
        if (driverMode != null && !driverMode.isEmpty()) nativeSetEnv("SIMS_VK_DRIVER", driverMode);
        if (customDrvDir != null && !customDrvDir.isEmpty() && customDrvLib != null && !customDrvLib.isEmpty()) {
            nativeSetEnv("SIMS_VK_DRIVER_DIR", customDrvDir);
            nativeSetEnv("SIMS_VK_DRIVER_LIB", customDrvLib);
            if (customDrvName != null) nativeSetEnv("SIMS_VK_DRIVER_NAME", customDrvName);
        }
        nativeSetEnv("TM_REFRESH_HZ", maxFps > 0 ? String.valueOf(maxFps) : "60");
        nativeSetMaxFps(maxFps);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);

        surfaceView = new SurfaceView(this);
        surfaceView.getHolder().addCallback(this);
        root.addView(surfaceView, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));

        // Hidden IME EditText (NO_SUGGESTIONS + TextWatcher so Gboard/Samsung Keyboard commitText works!)
        imeSink = new EditText(this);
        imeSink.setInputType(InputType.TYPE_CLASS_TEXT
                | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        imeSink.setAlpha(0f);
        imeSink.setWidth(1);
        imeSink.setHeight(1);
        imeGuard = true;
        imeSink.setText(" ");
        imeSink.setSelection(1);
        imeGuard = false;
        imeSink.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
            @Override public void afterTextChanged(Editable s) {
                if (imeGuard) return;
                String txt = s.toString();
                if (txt.isEmpty()) {
                    // Sentinel space deleted -> send Backspace (VK_BACK = 0x08)
                    nativeKey(0x08, true);
                    handler.postDelayed(() -> nativeKey(0x08, false), 45);
                } else {
                    for (int i = 0; i < txt.length(); i++) {
                        char ch = txt.charAt(i);
                        if (i == 0 && ch == ' ') continue; // skip sentinel
                        if (ch == '\n' || ch == '\r') {
                            nativeKey(0x0D, true);
                            handler.postDelayed(() -> nativeKey(0x0D, false), 45);
                        } else if (ch >= 0x20) {
                            nativeChar(ch);
                        }
                    }
                }
                imeGuard = true;
                s.replace(0, s.length(), " ");
                imeSink.setSelection(1);
                imeGuard = false;
            }
        });
        imeSink.setOnKeyListener((v, keyCode, event) -> handleAndroidKey(keyCode, event));
        root.addView(imeSink, new FrameLayout.LayoutParams(1, 1));

        touchOverlay = new SimsTouchOverlay(this, new SimsTouchOverlay.Callbacks() {
            @Override
            public void onMouse(float nx, float ny, int buttons, int wheel) {
                nativeMouse(nx, ny, buttons, wheel);
            }

            @Override
            public void onKeyTap(int vk) {
                nativeKey(vk, true);
                handler.postDelayed(() -> nativeKey(vk, false), 65);
            }

            @Override
            public void onToggleKeyboard() {
                imeSink.requestFocus();
                InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
                if (imm != null) imm.toggleSoftInput(InputMethodManager.SHOW_FORCED, 0);
            }

            @Override
            public void onRequestQuit() {
                confirmQuit();
            }
        });
        root.addView(touchOverlay, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));

        statusBanner = new TextView(this);
        statusBanner.setText(S.t(R.string.game_starting));
        statusBanner.setTextColor(0xEEFFFFFF);
        statusBanner.setBackgroundColor(0xAA0B1220);
        statusBanner.setTextSize(13f);
        int pad = Math.round(12 * getResources().getDisplayMetrics().density);
        statusBanner.setPadding(pad, pad / 2, pad, pad / 2);
        FrameLayout.LayoutParams blp = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        blp.bottomMargin = pad * 2;
        root.addView(statusBanner, blp);

        setContentView(root);
        hideSystemBars();

        if (!started) {
            started = true;
            nativeStart(exeFile.getAbsolutePath(), gameDir, userDir, tempDir);
            handler.postDelayed(pollTask, 250);
        }
    }

    private void computeResolution(int viewW, int viewH) {
        if (viewW <= 0 || viewH <= 0) return;
        if (targetHeight <= 0 || viewH <= targetHeight) {
            reqW = viewW;
            reqH = viewH;
        } else {
            reqH = targetHeight;
            reqW = Math.max(640, (int) Math.round((double) viewW * targetHeight / (double) viewH));
            reqW &= ~1;
            reqH &= ~1;
        }
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        computeResolution(surfaceView.getWidth(), surfaceView.getHeight());
        if (reqW > 0 && reqH > 0) holder.setFixedSize(reqW, reqH);
        nativeSetSurface(holder.getSurface(), reqW, reqH);
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        if (reqW <= 0 || reqH <= 0) {
            computeResolution(width, height);
            nativeSetSurface(holder.getSurface(), reqW, reqH);
        }
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        nativeSetSurface(null, 0, 0);
    }

    @Override
    protected void onPause() {
        super.onPause();
        nativePause(true);
    }

    @Override
    protected void onResume() {
        super.onResume();
        hideSystemBars();
        nativePause(false);
    }

    @Override
    public void onBackPressed() {
        confirmQuit();
    }

    private void confirmQuit() {
        new AlertDialog.Builder(this)
                .setTitle(S.t(R.string.quit_title))
                .setMessage(S.t(R.string.quit_msg))
                .setNegativeButton(S.t(R.string.btn_cancel), null)
                .setPositiveButton(S.t(R.string.btn_confirm_quit), (d, w) -> cleanExit())
                .show();
    }

    private void cleanExit() {
        nativeRequestExit();
        finishAndRemoveTask();
        handler.postDelayed(() -> android.os.Process.killProcess(android.os.Process.myPid()), 150);
    }

    @Override
    protected void onDestroy() {
        handler.removeCallbacksAndMessages(null);
        nativeRequestExit();
        super.onDestroy();
        android.os.Process.killProcess(android.os.Process.myPid());
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent ev) {
        if (touchOverlay != null && touchOverlay.onGenericMotionEvent(ev)) return true;
        return super.dispatchGenericMotionEvent(ev);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (handleAndroidKey(event.getKeyCode(), event)) return true;
        return super.dispatchKeyEvent(event);
    }

    private boolean handleAndroidKey(int keyCode, KeyEvent event) {
        if (keyCode == KeyEvent.KEYCODE_VOLUME_UP || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN
                || keyCode == KeyEvent.KEYCODE_VOLUME_MUTE) return false;
        if (keyCode == KeyEvent.KEYCODE_BACK) {
            if (event.getAction() == KeyEvent.ACTION_UP) confirmQuit();
            return true;
        }
        int vk = androidKeyToVk(keyCode);
        if (vk == 0) return false;
        boolean down = event.getAction() == KeyEvent.ACTION_DOWN;
        if (event.getAction() == KeyEvent.ACTION_DOWN || event.getAction() == KeyEvent.ACTION_UP) {
            nativeKey(vk, down);
            return true;
        }
        return false;
    }

    private static int androidKeyToVk(int kc) {
        if (kc >= KeyEvent.KEYCODE_A && kc <= KeyEvent.KEYCODE_Z) return 0x41 + (kc - KeyEvent.KEYCODE_A);
        if (kc >= KeyEvent.KEYCODE_0 && kc <= KeyEvent.KEYCODE_9) return 0x30 + (kc - KeyEvent.KEYCODE_0);
        switch (kc) {
            case KeyEvent.KEYCODE_ENTER: return 0x0D;
            case KeyEvent.KEYCODE_DEL: return 0x08;
            case KeyEvent.KEYCODE_SPACE: return 0x20;
            case KeyEvent.KEYCODE_ESCAPE: return 0x1B;
            case KeyEvent.KEYCODE_TAB: return 0x09;
            case KeyEvent.KEYCODE_DPAD_LEFT: return 0x25;
            case KeyEvent.KEYCODE_DPAD_UP: return 0x26;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return 0x27;
            case KeyEvent.KEYCODE_DPAD_DOWN: return 0x28;
            case KeyEvent.KEYCODE_MINUS: return 0xBD;
            case KeyEvent.KEYCODE_EQUALS: return 0xBB;
            case KeyEvent.KEYCODE_COMMA: return 0xBC;
            case KeyEvent.KEYCODE_PERIOD: return 0xBE;
            case KeyEvent.KEYCODE_PAGE_UP: return 0x21;
            case KeyEvent.KEYCODE_PAGE_DOWN: return 0x22;
            case KeyEvent.KEYCODE_MOVE_HOME: return 0x24;
            case KeyEvent.KEYCODE_MOVE_END: return 0x23;
            case KeyEvent.KEYCODE_FORWARD_DEL: return 0x2E;
            default: return 0;
        }
    }

    @SuppressWarnings("deprecation")
    private void hideSystemBars() {
        if (Build.VERSION.SDK_INT >= 30) {
            View decor = getWindow() != null ? getWindow().peekDecorView() : null;
            WindowInsetsController c = decor != null ? getWindow().getInsetsController() : null;
            if (c != null) {
                c.hide(WindowInsets.Type.systemBars());
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            getWindow().getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        }
    }
}
