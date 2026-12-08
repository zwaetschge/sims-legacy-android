package ch.plum.simsrecomp;

import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Mouse-first touch overlay designed for The Sims Legacy Collection:
 *   - 1-finger tap / drag = Left Click + Drag at exact 1:1 coordinates (never swallows menu clicks!)
 *   - Pan toggle OR 1-finger long-press (350 ms) OR 2-finger tap = Right Click (camera pan in The Sims!)
 *   - 2-finger pinch = Mouse Wheel (zoom in / out)
 *   - Collapsible top-right pill bar for quick Pan/Click toggle, Right-Click, Speed 1/2/3, Pause, Keyboard, Quit.
 */
final class SimsTouchOverlay extends FrameLayout {
    interface Callbacks {
        void onMouse(float nx, float ny, int buttons, int wheel);
        void onKeyTap(int vk);
        void onToggleKeyboard();
        void onRequestQuit();
    }

    private final Callbacks cb;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private boolean panMode = false;
    private boolean hudExpanded = false;
    private boolean longPressFired = false;
    private boolean multiActive = false;
    private float downX, downY, lastNx = 0.5f, lastNy = 0.5f;
    private float prevPinchDist = 0f;
    private int activeButtons = 0;

    private final LinearLayout bar;
    private final TextView btnToggle;
    private final TextView btnMode;

    private final Runnable longPressTask;

    SimsTouchOverlay(Context ctx, Callbacks cb) {
        super(ctx);
        this.cb = cb;
        this.longPressTask = () -> {
            if (!multiActive && (activeButtons & 1) != 0 && !panMode) {
                longPressFired = true;
                activeButtons = 2;
                this.cb.onMouse(lastNx, lastNy, 2, 0);
            }
        };

        LinearLayout container = new LinearLayout(ctx);
        container.setOrientation(LinearLayout.HORIZONTAL);
        container.setGravity(Gravity.CENTER_VERTICAL);
        int pad = dp(6);
        container.setPadding(pad, pad, pad, pad);

        bar = new LinearLayout(ctx);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setVisibility(View.GONE);

        btnMode = makePill(ctx, S.t(R.string.hud_click), 0xDD10B981);
        btnMode.setOnClickListener(v -> {
            panMode = !panMode;
            btnMode.setText(panMode ? S.t(R.string.hud_pan) : S.t(R.string.hud_click));
            setPillBg(btnMode, panMode ? 0xDD2563EB : 0xDD10B981);
        });
        bar.addView(btnMode);

        TextView btnRClick = makePill(ctx, S.t(R.string.hud_rclick), 0xCC1E293B);
        btnRClick.setOnClickListener(v -> {
            cb.onMouse(lastNx, lastNy, 2, 0);
            handler.postDelayed(() -> cb.onMouse(lastNx, lastNy, 0, 0), 60);
        });
        bar.addView(btnRClick);

        // Game speeds: '1' (0x31), '2' (0x32), '3' (0x33), Pause 'P' (0x50)
        for (int s = 1; s <= 3; s++) {
            final int vk = 0x30 + s;
            TextView sp = makePill(ctx, s + "x", 0xCC1E293B);
            sp.setOnClickListener(v -> cb.onKeyTap(vk));
            bar.addView(sp);
        }

        TextView btnPause = makePill(ctx, S.t(R.string.hud_pause), 0xCC1E293B);
        btnPause.setOnClickListener(v -> cb.onKeyTap(0x50));
        bar.addView(btnPause);

        TextView btnKbd = makePill(ctx, S.t(R.string.hud_kbd), 0xCC1E293B);
        btnKbd.setOnClickListener(v -> cb.onToggleKeyboard());
        bar.addView(btnKbd);

        TextView btnQuit = makePill(ctx, S.t(R.string.hud_quit), 0xCC991B1B);
        btnQuit.setOnClickListener(v -> cb.onRequestQuit());
        bar.addView(btnQuit);

        btnToggle = makePill(ctx, S.t(R.string.hud_show), 0xAA0F172A);
        btnToggle.setOnClickListener(v -> {
            hudExpanded = !hudExpanded;
            bar.setVisibility(hudExpanded ? View.VISIBLE : View.GONE);
            btnToggle.setText(hudExpanded ? S.t(R.string.hud_hide) : S.t(R.string.hud_show));
        });

        container.addView(bar);
        container.addView(btnToggle);
        LayoutParams lp = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.END);
        lp.topMargin = dp(8);
        lp.rightMargin = dp(8);
        addView(container, lp);
    }

    private TextView makePill(Context ctx, String label, int bgColor) {
        TextView tv = new TextView(ctx);
        tv.setText(label);
        tv.setTextColor(0xEEFFFFFF);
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

    @Override
    public boolean onTouchEvent(MotionEvent ev) {
        int w = Math.max(1, getWidth());
        int h = Math.max(1, getHeight());
        int action = ev.getActionMasked();
        int count = ev.getPointerCount();

        if (count >= 2) {
            handler.removeCallbacks(longPressTask);
            float dx = ev.getX(0) - ev.getX(1);
            float dy = ev.getY(0) - ev.getY(1);
            float dist = (float) Math.hypot(dx, dy);
            float cx = clamp01(((ev.getX(0) + ev.getX(1)) * 0.5f) / w);
            float cy = clamp01(((ev.getY(0) + ev.getY(1)) * 0.5f) / h);
            if (!multiActive) {
                multiActive = true;
                prevPinchDist = dist;
                if (activeButtons != 0) {
                    activeButtons = 0;
                    cb.onMouse(lastNx, lastNy, 0, 0);
                }
            } else if (action == MotionEvent.ACTION_MOVE) {
                float delta = dist - prevPinchDist;
                if (Math.abs(delta) > dp(26)) {
                    int wheel = delta > 0 ? 120 : -120;
                    cb.onMouse(cx, cy, 0, wheel);
                    prevPinchDist = dist;
                }
            } else if (action == MotionEvent.ACTION_POINTER_UP && count == 2) {
                // Quick 2-finger tap triggers Right-Click
                if (Math.abs(dist - prevPinchDist) < dp(16)) {
                    cb.onMouse(cx, cy, 2, 0);
                    handler.postDelayed(() -> cb.onMouse(cx, cy, 0, 0), 50);
                }
            }
            return true;
        }

        float nx = clamp01(ev.getX() / w);
        float ny = clamp01(ev.getY() / h);
        lastNx = nx;
        lastNy = ny;

        switch (action) {
            case MotionEvent.ACTION_DOWN:
                multiActive = false;
                longPressFired = false;
                downX = ev.getX();
                downY = ev.getY();
                activeButtons = panMode ? 2 : 1;
                cb.onMouse(nx, ny, activeButtons, 0);
                if (!panMode) {
                    handler.removeCallbacks(longPressTask);
                    handler.postDelayed(longPressTask, 380);
                }
                return true;

            case MotionEvent.ACTION_MOVE:
                if (multiActive) return true;
                if (Math.hypot(ev.getX() - downX, ev.getY() - downY) > dp(12)) {
                    handler.removeCallbacks(longPressTask);
                }
                cb.onMouse(nx, ny, activeButtons, 0);
                return true;

            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                handler.removeCallbacks(longPressTask);
                if (!multiActive && activeButtons != 0) {
                    cb.onMouse(nx, ny, 0, 0);
                }
                activeButtons = 0;
                multiActive = false;
                longPressFired = false;
                return true;
        }
        return true;
    }
}
