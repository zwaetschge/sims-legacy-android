package ch.plum.simsrecomp;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Mobile-first touch, stylus & mouse overlay built specifically for The Sims: Legacy Collection.
 *
 * Three instant 1-tap modes (persisted across launches):
 *   1. Smart Touch (default):
 *        - 1-finger tap  = clean Left-Click (move -> press -> 55 ms hold -> release; zero stray clicks!)
 *        - 1-finger drag = smooth Camera Pan (Right-Click drag) in the game world, or Left-Drag inside the bottom-left UI panel
 *        - 1-finger hold = haptic Right-Click (or Right-Drag if moved after hold) without firing Left-Click first
 *        - 2-finger drag = smooth Camera Pan (Right-Click drag)
 *        - 2-finger pinch = smooth Zoom In / Out (exact ±1 WHEEL_DELTA notch per pinch step)
 *        - 2-finger tap  = instant Right-Click
 *   2. Build / Drag Mode:
 *        - 1-finger tap/drag = immediate 1:1 Left-Click + Drag (walls, floors, pools, rotating furniture)
 *        - 2-finger drag / pinch / tap = Camera Pan / Zoom / Right-Click
 *   3. Trackpad / Cursor Mode:
 *        - Visible crisp on-screen pointer moved smoothly by 1-finger drag (pure hover without thumb occlusion)
 *        - 1-finger tap = Left-Click, double-tap & hold = Left-Drag, long-press = Right-Click
 *        - 2-finger drag / pinch / tap = Camera Pan / Zoom / Right-Click
 *
 * Physical Bluetooth/USB mice and S-Pen styluses work 1:1 natively (hover, scroll wheel, buttons)
 * and automatically hide touch-only pills until finger touch resumes.
 */
final class SimsTouchOverlay extends FrameLayout {
    interface Callbacks {
        void onMouse(float nx, float ny, int buttons, int wheel);
        void onKeyTap(int vk);
        void onToggleKeyboard();
        void onRequestQuit();
    }

    private static final String PREFS = "sims_touch_prefs";
    private static final String KEY_MODE = "touch_mode";

    static final int MODE_SMART  = 0;
    static final int MODE_BUILD  = 1;
    static final int MODE_CURSOR = 2;

    private static final int GESTURE_NONE        = 0;
    private static final int GESTURE_PENDING     = 1;
    private static final int GESTURE_LEFT_DRAG   = 2;
    private static final int GESTURE_RIGHT_PAN   = 3;
    private static final int GESTURE_CURSOR_MOVE = 4;
    private static final int GESTURE_MULTI       = 5;

    private static final int MULTI_DECIDING = 0;
    private static final int MULTI_PAN      = 1;
    private static final int MULTI_PINCH    = 2;

    private static final long LONG_PRESS_MS = 360L;
    private static final long TAP_HOLD_MS   = 55L;
    private static final long DOUBLE_TAP_MS = 340L;
    private static final float CURSOR_GAIN  = 1.35f;

    private final Callbacks cb;
    private final SharedPreferences prefs;
    private final Handler handler = new Handler(Looper.getMainLooper());

    private int mode = MODE_SMART;
    private boolean hudExpanded = false;
    private boolean hardwarePointerActive = false;

    // Normalized cursor position (0..1)
    private float cursorNx = 0.5f, cursorNy = 0.5f;

    // Active single-finger gesture tracking
    private int gesture = GESTURE_NONE;
    private int activeButtons = 0;
    private float downX, downY, prevX, prevY;
    private float downNx, downNy;
    private long downTimeMs = 0L;
    private long lastTapTimeMs = 0L;
    private float lastTapX, lastTapY;
    private boolean longPressTriggered = false;
    private Runnable pendingClickTask = null;
    private Runnable pendingReleaseTask = null;

    // Two-finger pan & pinch tracking
    private int multiKind = MULTI_DECIDING;
    private float multiStartDist = 0f;
    private float multiPrevDist = 0f;
    private float multiStartCx = 0f, multiStartCy = 0f;
    private float multiAnchorNx = 0.5f, multiAnchorNy = 0.5f;
    private long multiDownTimeMs = 0L;

    // Visual feedback state (drawn directly on overlay canvas — zero view churn)
    private float rippleX, rippleY;
    private int rippleColor = 0xFF10B981;
    private long rippleStartMs = 0L;
    private static final long RIPPLE_DUR_MS = 220L;

    private boolean showPanVisual = false;
    private float panAnchorPxX, panAnchorPxY, panCurrPxX, panCurrPxY;

    private final Paint paintRipple = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint paintPanLine = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint paintPanDot = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint paintCursorFill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint paintCursorStroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path cursorPath = new Path();

    // HUD views
    private final LinearLayout topRoot;
    private final LinearLayout expandedPanel;
    private final TextView btnModeQuick;
    private final TextView btnToggle;
    private final TextView hintBanner;

    private final Runnable hideHintTask;
    private final Runnable longPressTask;
    private final Runnable animTick;

    SimsTouchOverlay(Context ctx, Callbacks cb) {
        super(ctx);
        this.cb = cb;
        this.prefs = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        this.mode = clampMode(prefs.getInt(KEY_MODE, MODE_SMART));

        setWillNotDraw(false);
        setFocusable(false);

        paintRipple.setStyle(Paint.Style.STROKE);
        paintRipple.setStrokeWidth(dp(2));

        paintPanLine.setStyle(Paint.Style.STROKE);
        paintPanLine.setStrokeWidth(dp(2));
        paintPanLine.setColor(0x9938BDF8);

        paintPanDot.setStyle(Paint.Style.FILL);
        paintPanDot.setColor(0xCC38BDF8);

        paintCursorFill.setStyle(Paint.Style.FILL);
        paintCursorFill.setColor(0xF5FFFFFF);

        paintCursorStroke.setStyle(Paint.Style.STROKE);
        paintCursorStroke.setStrokeWidth(dp(2));
        paintCursorStroke.setStrokeJoin(Paint.Join.ROUND);
        paintCursorStroke.setColor(0xEE0F172A);

        this.animTick = new Runnable() {
            @Override
            public void run() {
                if (SystemClock.uptimeMillis() - rippleStartMs < RIPPLE_DUR_MS) {
                    invalidate();
                    handler.postDelayed(this, 16);
                } else {
                    invalidate();
                }
            }
        };

        this.longPressTask = () -> {
            if (gesture == GESTURE_PENDING && !longPressTriggered) {
                longPressTriggered = true;
                performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
                float rx = (mode == MODE_CURSOR) ? cursorNx * Math.max(1, getWidth()) : downX;
                float ry = (mode == MODE_CURSOR) ? cursorNy * Math.max(1, getHeight()) : downY;
                triggerRipple(rx, ry, 0xFFF59E0B);
                // Hold Right-Button cleanly (no preceding Left-Click!) so releasing performs Right-Click
                // and dragging after long-press pans smoothly.
                float tx = (mode == MODE_CURSOR) ? cursorNx : downNx;
                float ty = (mode == MODE_CURSOR) ? cursorNy : downNy;
                gesture = GESTURE_RIGHT_PAN;
                activeButtons = 2;
                panAnchorPxX = rx;
                panAnchorPxY = ry;
                panCurrPxX = rx;
                panCurrPxY = ry;
                showPanVisual = true;
                cb.onMouse(tx, ty, 0, 0);
                cb.onMouse(tx, ty, 2, 0);
                invalidate();
            }
        };

        // Top-right HUD root (compact vertical container: collapsed = 2 tiny pills, expanded = 2 clean rows)
        topRoot = new LinearLayout(ctx);
        topRoot.setOrientation(LinearLayout.VERTICAL);
        topRoot.setGravity(Gravity.END);

        LinearLayout headerRow = new LinearLayout(ctx);
        headerRow.setOrientation(LinearLayout.HORIZONTAL);
        headerRow.setGravity(Gravity.CENTER_VERTICAL | Gravity.END);

        btnModeQuick = makePill(ctx, modeLabel(mode), modeColor(mode));
        btnModeQuick.setOnClickListener(v -> cycleMode());
        headerRow.addView(btnModeQuick);

        btnToggle = makePill(ctx, S.t(R.string.hud_show), 0xBB0F172A);
        btnToggle.setOnClickListener(v -> toggleHud());
        headerRow.addView(btnToggle);

        topRoot.addView(headerRow);

        expandedPanel = new LinearLayout(ctx);
        expandedPanel.setOrientation(LinearLayout.VERTICAL);
        expandedPanel.setGravity(Gravity.END);
        expandedPanel.setVisibility(View.GONE);
        LinearLayout.LayoutParams epLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        epLp.topMargin = dp(5);
        expandedPanel.setLayoutParams(epLp);

        // Row 1: Camera & Build shortcuts (Rotate CCW/CW, Floor Up/Down, Walls, Right-Click)
        LinearLayout row1 = new LinearLayout(ctx);
        row1.setOrientation(LinearLayout.HORIZONTAL);
        row1.setGravity(Gravity.CENTER_VERTICAL | Gravity.END);

        row1.addView(makeKeyPill(ctx, "↶", 0xBC, 0xCC1E293B)); // ',' rotate CCW
        row1.addView(makeKeyPill(ctx, "↷", 0xBE, 0xCC1E293B)); // '.' rotate CW
        row1.addView(makeKeyPill(ctx, "▲", 0x21, 0xCC1E293B)); // PageUp floor up
        row1.addView(makeKeyPill(ctx, "▼", 0x22, 0xCC1E293B)); // PageDown floor down
        row1.addView(makeKeyPill(ctx, S.t(R.string.hud_walls), 0x24, 0xCC1E293B)); // Home cycle walls

        TextView btnRClick = makePill(ctx, S.t(R.string.hud_rclick), 0xCC1E293B);
        btnRClick.setOnClickListener(v -> {
            triggerRipple(cursorNx * Math.max(1, getWidth()), cursorNy * Math.max(1, getHeight()), 0xFFF59E0B);
            fireRightClick(cursorNx, cursorNy);
        });
        row1.addView(btnRClick);
        expandedPanel.addView(row1);

        // Row 2: Speeds, Next Sim, Keyboard, Quit
        LinearLayout row2 = new LinearLayout(ctx);
        row2.setOrientation(LinearLayout.HORIZONTAL);
        row2.setGravity(Gravity.CENTER_VERTICAL | Gravity.END);
        LinearLayout.LayoutParams r2Lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        r2Lp.topMargin = dp(4);
        row2.setLayoutParams(r2Lp);

        row2.addView(makeKeyPill(ctx, S.t(R.string.hud_pause), 0x50, 0xCC1E293B)); // 'P'
        row2.addView(makeKeyPill(ctx, "1x", 0x31, 0xCC1E293B));
        row2.addView(makeKeyPill(ctx, "2x", 0x32, 0xCC1E293B));
        row2.addView(makeKeyPill(ctx, "3x", 0x33, 0xCC1E293B));
        row2.addView(makeKeyPill(ctx, S.t(R.string.hud_sim), 0x20, 0xCC1E293B)); // Space = next Sim

        TextView btnKbd = makePill(ctx, S.t(R.string.hud_kbd), 0xCC1E293B);
        btnKbd.setOnClickListener(v -> cb.onToggleKeyboard());
        row2.addView(btnKbd);

        TextView btnQuit = makePill(ctx, S.t(R.string.hud_quit), 0xCC991B1B);
        btnQuit.setOnClickListener(v -> cb.onRequestQuit());
        row2.addView(btnQuit);
        expandedPanel.addView(row2);

        topRoot.addView(expandedPanel);

        LayoutParams rootLp = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.END);
        rootLp.topMargin = dp(8);
        rootLp.rightMargin = dp(8);
        addView(topRoot, rootLp);

        // Non-blocking transient gesture hint pill (top-center, auto-fades after 2.6 s)
        hintBanner = new TextView(ctx);
        hintBanner.setTextColor(0xF0FFFFFF);
        hintBanner.setTextSize(12f);
        hintBanner.setPadding(dp(12), dp(6), dp(12), dp(6));
        setPillBg(hintBanner, 0xCC0F172A);
        hintBanner.setVisibility(View.GONE);
        LayoutParams hLp = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        hLp.topMargin = dp(10);
        addView(hintBanner, hLp);

        this.hideHintTask = () -> hintBanner.animate().alpha(0f).setDuration(250)
                .withEndAction(() -> hintBanner.setVisibility(View.GONE)).start();
    }

    private int clampMode(int m) {
        return (m >= MODE_SMART && m <= MODE_CURSOR) ? m : MODE_SMART;
    }

    private String modeLabel(int m) {
        if (m == MODE_BUILD) return S.t(R.string.hud_mode_build);
        if (m == MODE_CURSOR) return S.t(R.string.hud_mode_cursor);
        return S.t(R.string.hud_mode_smart);
    }

    private String modeHint(int m) {
        if (m == MODE_BUILD) return S.t(R.string.hud_hint_build);
        if (m == MODE_CURSOR) return S.t(R.string.hud_hint_cursor);
        return S.t(R.string.hud_hint_smart);
    }

    private int modeColor(int m) {
        if (m == MODE_BUILD) return 0xDD2563EB;
        if (m == MODE_CURSOR) return 0xDD7C3AED;
        return 0xDD10B981;
    }

    private void cycleMode() {
        releaseActiveButtons();
        mode = (mode + 1) % 3;
        prefs.edit().putInt(KEY_MODE, mode).apply();
        btnModeQuick.setText(modeLabel(mode));
        setPillBg(btnModeQuick, modeColor(mode));
        showTransientHint(modeHint(mode));
        invalidate();
    }

    private void toggleHud() {
        hudExpanded = !hudExpanded;
        expandedPanel.setVisibility(hudExpanded ? View.VISIBLE : View.GONE);
        btnToggle.setText(hudExpanded ? S.t(R.string.hud_hide) : S.t(R.string.hud_show));
    }

    void showTransientHint(String msg) {
        handler.removeCallbacks(hideHintTask);
        hintBanner.animate().cancel();
        hintBanner.setText(msg);
        hintBanner.setAlpha(1f);
        hintBanner.setVisibility(View.VISIBLE);
        handler.postDelayed(hideHintTask, 2800);
    }

    void setHardwarePointerActive(boolean active) {
        if (hardwarePointerActive == active) return;
        hardwarePointerActive = active;
        btnModeQuick.setVisibility(active ? View.GONE : View.VISIBLE);
        invalidate();
    }

    private TextView makeKeyPill(Context ctx, String label, final int vk, int bgColor) {
        TextView tv = makePill(ctx, label, bgColor);
        tv.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            cb.onKeyTap(vk);
        });
        return tv;
    }

    private TextView makePill(Context ctx, String label, int bgColor) {
        TextView tv = new TextView(ctx);
        tv.setText(label);
        tv.setTextColor(0xF2FFFFFF);
        tv.setTextSize(12f);
        tv.setPadding(dp(10), dp(6), dp(10), dp(6));
        setPillBg(tv, bgColor);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.leftMargin = dp(4);
        tv.setLayoutParams(lp);
        return tv;
    }

    private void setPillBg(View v, int color) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(14));
        d.setStroke(dp(1), 0x55FFFFFF);
        v.setBackground(d);
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    private float clamp01(float v) {
        return v < 0f ? 0f : (v > 1f ? 1f : v);
    }

    /** Bottom-left Sims control wheel / catalog area where 1-finger drag should left-drag UI controls. */
    private boolean isInSimsUiCorner(float nx, float ny) {
        return nx < 0.30f && ny > 0.68f;
    }

    private void triggerRipple(float px, float py, int color) {
        rippleX = px;
        rippleY = py;
        rippleColor = color;
        rippleStartMs = SystemClock.uptimeMillis();
        handler.removeCallbacks(animTick);
        handler.post(animTick);
    }

    private void cancelPendingTap() {
        if (pendingClickTask != null) {
            handler.removeCallbacks(pendingClickTask);
            pendingClickTask = null;
        }
        if (pendingReleaseTask != null) {
            handler.removeCallbacks(pendingReleaseTask);
            pendingReleaseTask = null;
            if (activeButtons != 0) {
                activeButtons = 0;
                cb.onMouse(cursorNx, cursorNy, 0, 0);
            }
        }
    }

    private void releaseActiveButtons() {
        handler.removeCallbacks(longPressTask);
        cancelPendingTap();
        if (activeButtons != 0) {
            activeButtons = 0;
            cb.onMouse(cursorNx, cursorNy, 0, 0);
        }
        showPanVisual = false;
        gesture = GESTURE_NONE;
        invalidate();
    }

    /** Clean hover -> press -> 55 ms hold -> release so Sims UI & pie menus never drop fast taps. */
    private void fireLeftClick(final float nx, final float ny) {
        cancelPendingTap();
        cursorNx = nx;
        cursorNy = ny;
        cb.onMouse(nx, ny, 0, 0);
        pendingClickTask = () -> {
            pendingClickTask = null;
            activeButtons = 1;
            cb.onMouse(nx, ny, 1, 0);
            pendingReleaseTask = () -> {
                pendingReleaseTask = null;
                activeButtons = 0;
                cb.onMouse(nx, ny, 0, 0);
            };
            handler.postDelayed(pendingReleaseTask, TAP_HOLD_MS);
        };
        handler.postDelayed(pendingClickTask, 12);
    }

    private void fireRightClick(final float nx, final float ny) {
        cancelPendingTap();
        cursorNx = nx;
        cursorNy = ny;
        cb.onMouse(nx, ny, 0, 0);
        pendingClickTask = () -> {
            pendingClickTask = null;
            activeButtons = 2;
            cb.onMouse(nx, ny, 2, 0);
            pendingReleaseTask = () -> {
                pendingReleaseTask = null;
                activeButtons = 0;
                cb.onMouse(nx, ny, 0, 0);
            };
            handler.postDelayed(pendingReleaseTask, TAP_HOLD_MS);
        };
        handler.postDelayed(pendingClickTask, 12);
    }

    /** Physical Bluetooth/USB mouse hover & scroll wheel support. */
    @Override
    public boolean onGenericMotionEvent(MotionEvent ev) {
        int src = ev.getSource();
        if ((src & InputDevice.SOURCE_CLASS_POINTER) == 0) return super.onGenericMotionEvent(ev);
        int w = Math.max(1, getWidth());
        int h = Math.max(1, getHeight());
        float nx = clamp01(ev.getX() / w);
        float ny = clamp01(ev.getY() / h);
        cursorNx = nx;
        cursorNy = ny;

        int tool = ev.getToolType(0);
        if (tool == MotionEvent.TOOL_TYPE_MOUSE || tool == MotionEvent.TOOL_TYPE_STYLUS) {
            setHardwarePointerActive(true);
        }

        int action = ev.getActionMasked();
        if (action == MotionEvent.ACTION_HOVER_MOVE || action == MotionEvent.ACTION_HOVER_ENTER) {
            cb.onMouse(nx, ny, mapHardwareButtons(ev), 0);
            return true;
        }
        if (action == MotionEvent.ACTION_SCROLL) {
            float vs = ev.getAxisValue(MotionEvent.AXIS_VSCROLL);
            if (vs != 0f) {
                int notch = vs > 0f ? 1 : -1;
                cb.onMouse(nx, ny, mapHardwareButtons(ev), notch);
                return true;
            }
        }
        return super.onGenericMotionEvent(ev);
    }

    private static int mapHardwareButtons(MotionEvent ev) {
        int st = ev.getButtonState();
        int b = 0;
        if ((st & MotionEvent.BUTTON_PRIMARY) != 0) b |= 1;
        if ((st & MotionEvent.BUTTON_SECONDARY) != 0) b |= 2;
        if ((st & MotionEvent.BUTTON_TERTIARY) != 0) b |= 4;
        return b;
    }

    @Override
    public boolean onTouchEvent(MotionEvent ev) {
        int w = Math.max(1, getWidth());
        int h = Math.max(1, getHeight());
        int action = ev.getActionMasked();
        int count = ev.getPointerCount();

        // Direct 1:1 hardware mouse or stylus input (bypasses finger gesture heuristics)
        int tool = ev.getToolType(0);
        if (tool == MotionEvent.TOOL_TYPE_MOUSE || tool == MotionEvent.TOOL_TYPE_STYLUS) {
            setHardwarePointerActive(true);
            float nx = clamp01(ev.getX() / w);
            float ny = clamp01(ev.getY() / h);
            cursorNx = nx;
            cursorNy = ny;
            int btns = mapHardwareButtons(ev);
            if (tool == MotionEvent.TOOL_TYPE_STYLUS) {
                boolean down = (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE);
                if (btns == 0 && down) btns = 1;
                if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) btns = 0;
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                btns = 0;
            }
            activeButtons = btns;
            cb.onMouse(nx, ny, btns, 0);
            return true;
        }

        setHardwarePointerActive(false);

        // ---------------- 2-Finger Universal Gestures (Pan + Pinch Zoom + 2-Finger Right-Click) ----------------
        if (count >= 2) {
            handler.removeCallbacks(longPressTask);
            cancelPendingTap();

            float x0 = ev.getX(0), y0 = ev.getY(0);
            float x1 = ev.getX(1), y1 = ev.getY(1);
            float dist = (float) Math.hypot(x0 - x1, y0 - y1);
            float cxPx = (x0 + x1) * 0.5f;
            float cyPx = (y0 + y1) * 0.5f;
            float cx = clamp01(cxPx / w);
            float cy = clamp01(cyPx / h);

            if (gesture != GESTURE_MULTI) {
                if (activeButtons != 0) {
                    activeButtons = 0;
                    cb.onMouse(cursorNx, cursorNy, 0, 0);
                }
                gesture = GESTURE_MULTI;
                multiKind = MULTI_DECIDING;
                multiStartDist = dist;
                multiPrevDist = dist;
                multiStartCx = cxPx;
                multiStartCy = cyPx;
                multiAnchorNx = cx;
                multiAnchorNy = cy;
                multiDownTimeMs = SystemClock.uptimeMillis();
                showPanVisual = false;
                invalidate();
            } else if (action == MotionEvent.ACTION_MOVE) {
                float distDelta = Math.abs(dist - multiStartDist);
                float panDelta = (float) Math.hypot(cxPx - multiStartCx, cyPx - multiStartCy);

                if (multiKind == MULTI_DECIDING) {
                    if (distDelta > dp(26) && distDelta > panDelta * 1.15f) {
                        multiKind = MULTI_PINCH;
                        multiPrevDist = dist;
                    } else if (panDelta > dp(14)) {
                        multiKind = MULTI_PAN;
                        activeButtons = 2;
                        cursorNx = multiAnchorNx;
                        cursorNy = multiAnchorNy;
                        panAnchorPxX = multiStartCx;
                        panAnchorPxY = multiStartCy;
                        panCurrPxX = cxPx;
                        panCurrPxY = cyPx;
                        showPanVisual = true;
                        cb.onMouse(multiAnchorNx, multiAnchorNy, 0, 0);
                        cb.onMouse(multiAnchorNx, multiAnchorNy, 2, 0);
                    }
                }

                if (multiKind == MULTI_PINCH) {
                    float step = dist - multiPrevDist;
                    if (Math.abs(step) > dp(34)) {
                        // Exact ±1 wheel notch (input.c multiplies by WHEEL_DELTA=120!)
                        int notch = step > 0f ? 1 : -1;
                        cb.onMouse(cx, cy, 0, notch);
                        multiPrevDist = dist;
                    }
                } else if (multiKind == MULTI_PAN) {
                    cursorNx = cx;
                    cursorNy = cy;
                    panCurrPxX = cxPx;
                    panCurrPxY = cyPx;
                    cb.onMouse(cx, cy, 2, 0);
                    invalidate();
                }
            } else if (action == MotionEvent.ACTION_POINTER_UP && count == 2) {
                long held = SystemClock.uptimeMillis() - multiDownTimeMs;
                if (multiKind == MULTI_DECIDING && held < 300L) {
                    // Quick 2-finger tap -> clean Right-Click
                    float tx = (mode == MODE_CURSOR) ? cursorNx : cx;
                    float ty = (mode == MODE_CURSOR) ? cursorNy : cy;
                    triggerRipple(tx * w, ty * h, 0xFFF59E0B);
                    fireRightClick(tx, ty);
                } else if (activeButtons != 0) {
                    activeButtons = 0;
                    cb.onMouse(cursorNx, cursorNy, 0, 0);
                }
                showPanVisual = false;
                invalidate();
            }
            return true;
        }

        // ---------------- Single-Finger Touch Handling ----------------
        float px = ev.getX();
        float py = ev.getY();
        float nx = clamp01(px / w);
        float ny = clamp01(py / h);

        switch (action) {
            case MotionEvent.ACTION_DOWN: {
                handler.removeCallbacks(longPressTask);
                downX = prevX = px;
                downY = prevY = py;
                downNx = nx;
                downNy = ny;
                downTimeMs = SystemClock.uptimeMillis();
                longPressTriggered = false;
                showPanVisual = false;

                if (mode == MODE_BUILD) {
                    // Build/Drag mode: immediate 1:1 Left-Click + Drag for walls/floors/furniture rotation
                    cancelPendingTap();
                    gesture = GESTURE_LEFT_DRAG;
                    cursorNx = nx;
                    cursorNy = ny;
                    activeButtons = 1;
                    cb.onMouse(nx, ny, 0, 0);
                    cb.onMouse(nx, ny, 1, 0);
                    triggerRipple(px, py, 0xFF3B82F6);
                    return true;
                }

                if (mode == MODE_CURSOR) {
                    // Trackpad mode: double-tap-and-hold starts Left-Drag; otherwise decide tap vs cursor move
                    long dt = downTimeMs - lastTapTimeMs;
                    float dd = (float) Math.hypot(px - lastTapX, py - lastTapY);
                    if (dt < DOUBLE_TAP_MS && dd < dp(28)) {
                        cancelPendingTap();
                        gesture = GESTURE_LEFT_DRAG;
                        activeButtons = 1;
                        cb.onMouse(cursorNx, cursorNy, 1, 0);
                        triggerRipple(cursorNx * w, cursorNy * h, 0xFFA855F7);
                    } else {
                        gesture = GESTURE_PENDING;
                        handler.postDelayed(longPressTask, LONG_PRESS_MS);
                    }
                    return true;
                }

                // MODE_SMART: wait briefly before committing so taps, pans, long-presses & 2-finger gestures never clash!
                gesture = GESTURE_PENDING;
                handler.postDelayed(longPressTask, LONG_PRESS_MS);
                return true;
            }

            case MotionEvent.ACTION_MOVE: {
                if (gesture == GESTURE_MULTI) return true;
                float moved = (float) Math.hypot(px - downX, py - downY);
                float dx = px - prevX;
                float dy = py - prevY;
                prevX = px;
                prevY = py;

                if (gesture == GESTURE_PENDING && moved > dp(11)) {
                    handler.removeCallbacks(longPressTask);
                    if (mode == MODE_CURSOR) {
                        gesture = GESTURE_CURSOR_MOVE;
                    } else if (isInSimsUiCorner(downNx, downNy)) {
                        // Dragging inside Sims bottom-left UI panel = Left-Drag (sliders/scrollbars)
                        cancelPendingTap();
                        gesture = GESTURE_LEFT_DRAG;
                        cursorNx = downNx;
                        cursorNy = downNy;
                        activeButtons = 1;
                        cb.onMouse(downNx, downNy, 0, 0);
                        cb.onMouse(downNx, downNy, 1, 0);
                    } else {
                        // Dragging in the game world = smooth Camera Pan (Right-Click drag!)
                        cancelPendingTap();
                        gesture = GESTURE_RIGHT_PAN;
                        cursorNx = downNx;
                        cursorNy = downNy;
                        activeButtons = 2;
                        panAnchorPxX = downX;
                        panAnchorPxY = downY;
                        panCurrPxX = px;
                        panCurrPxY = py;
                        showPanVisual = true;
                        cb.onMouse(downNx, downNy, 0, 0);
                        cb.onMouse(downNx, downNy, 2, 0);
                    }
                }

                if (gesture == GESTURE_CURSOR_MOVE) {
                    cursorNx = clamp01(cursorNx + (dx * CURSOR_GAIN) / w);
                    cursorNy = clamp01(cursorNy + (dy * CURSOR_GAIN) / h);
                    cb.onMouse(cursorNx, cursorNy, 0, 0);
                    invalidate();
                } else if (gesture == GESTURE_LEFT_DRAG) {
                    if (mode == MODE_CURSOR) {
                        cursorNx = clamp01(cursorNx + (dx * CURSOR_GAIN) / w);
                        cursorNy = clamp01(cursorNy + (dy * CURSOR_GAIN) / h);
                        cb.onMouse(cursorNx, cursorNy, 1, 0);
                        invalidate();
                    } else {
                        cursorNx = nx;
                        cursorNy = ny;
                        cb.onMouse(nx, ny, 1, 0);
                    }
                } else if (gesture == GESTURE_RIGHT_PAN) {
                    if (mode == MODE_CURSOR) {
                        cursorNx = clamp01(cursorNx + (dx * CURSOR_GAIN) / w);
                        cursorNy = clamp01(cursorNy + (dy * CURSOR_GAIN) / h);
                        panCurrPxX = cursorNx * w;
                        panCurrPxY = cursorNy * h;
                    } else {
                        cursorNx = nx;
                        cursorNy = ny;
                        panCurrPxX = px;
                        panCurrPxY = py;
                    }
                    cb.onMouse(cursorNx, cursorNy, 2, 0);
                    invalidate();
                }
                return true;
            }

            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL: {
                handler.removeCallbacks(longPressTask);
                boolean canceled = (action == MotionEvent.ACTION_CANCEL);

                if (gesture == GESTURE_PENDING && !canceled) {
                    // Clean tap -> Left-Click!
                    float tx = (mode == MODE_CURSOR) ? cursorNx : downNx;
                    float ty = (mode == MODE_CURSOR) ? cursorNy : downNy;
                    lastTapTimeMs = SystemClock.uptimeMillis();
                    lastTapX = px;
                    lastTapY = py;
                    triggerRipple(tx * w, ty * h, mode == MODE_CURSOR ? 0xFFA855F7 : 0xFF10B981);
                    fireLeftClick(tx, ty);
                } else if (activeButtons != 0) {
                    activeButtons = 0;
                    cb.onMouse(cursorNx, cursorNy, 0, 0);
                }

                showPanVisual = false;
                gesture = GESTURE_NONE;
                longPressTriggered = false;
                invalidate();
                return true;
            }
        }
        return true;
    }

    @Override
    protected void dispatchDraw(Canvas canvas) {
        // 1. Subtle tap / right-click ripple ring
        long age = SystemClock.uptimeMillis() - rippleStartMs;
        if (rippleStartMs > 0 && age < RIPPLE_DUR_MS) {
            float t = age / (float) RIPPLE_DUR_MS;
            float r = dp(8) + t * dp(22);
            int alpha = Math.round((1f - t) * 210f);
            paintRipple.setColor((alpha << 24) | (rippleColor & 0x00FFFFFF));
            canvas.drawCircle(rippleX, rippleY, r, paintRipple);
        }

        // 2. Camera pan anchor & vector indicator during Right-Click drag
        if (showPanVisual) {
            canvas.drawCircle(panAnchorPxX, panAnchorPxY, dp(6), paintPanDot);
            canvas.drawLine(panAnchorPxX, panAnchorPxY, panCurrPxX, panCurrPxY, paintPanLine);
            canvas.drawCircle(panCurrPxX, panCurrPxY, dp(4), paintPanDot);
        }

        // 3. Crisp on-screen cursor arrow in Trackpad / Cursor mode
        if (mode == MODE_CURSOR && !hardwarePointerActive) {
            float cx = cursorNx * Math.max(1, getWidth());
            float cy = cursorNy * Math.max(1, getHeight());
            float s = dp(18);
            cursorPath.reset();
            cursorPath.moveTo(cx, cy);
            cursorPath.lineTo(cx, cy + s);
            cursorPath.lineTo(cx + s * 0.30f, cy + s * 0.74f);
            cursorPath.lineTo(cx + s * 0.54f, cy + s * 1.05f);
            cursorPath.lineTo(cx + s * 0.68f, cy + s * 0.96f);
            cursorPath.lineTo(cx + s * 0.45f, cy + s * 0.65f);
            cursorPath.lineTo(cx + s * 0.78f, cy + s * 0.62f);
            cursorPath.close();
            paintCursorFill.setColor(activeButtons == 1 ? 0xFF34D399 : (activeButtons == 2 ? 0xFFF59E0B : 0xF5FFFFFF));
            canvas.drawPath(cursorPath, paintCursorStroke);
            canvas.drawPath(cursorPath, paintCursorFill);
        }

        super.dispatchDraw(canvas);
    }
}
