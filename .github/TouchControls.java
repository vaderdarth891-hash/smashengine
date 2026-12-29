package org.smashengine.android;
import android.app.Activity;
import android.graphics.*;
import android.view.*;
import android.widget.FrameLayout;
import org.libsdl.app.SDLActivity;

class TouchControls {
    static void attach(Activity a, ViewGroup root) {
        FrameLayout f = new FrameLayout(a);
        float d = a.getResources().getDisplayMetrics().density;
        add(f, new Stick(a), d, 150, Gravity.BOTTOM | Gravity.LEFT, 24, 20);
        add(f, new Key(a, "A", KeyEvent.KEYCODE_J), d, 72, Gravity.BOTTOM | Gravity.RIGHT, 96, 24);
        add(f, new Key(a, "B", KeyEvent.KEYCODE_K), d, 64, Gravity.BOTTOM | Gravity.RIGHT, 180, 24);
        add(f, new Key(a, "JUMP", KeyEvent.KEYCODE_SPACE), d, 64, Gravity.BOTTOM | Gravity.RIGHT, 24, 90);
        add(f, new Key(a, "SHIELD", KeyEvent.KEYCODE_L), d, 56, Gravity.BOTTOM | Gravity.RIGHT, 110, 110);
        add(f, new Key(a, "GRAB", KeyEvent.KEYCODE_I), d, 56, Gravity.BOTTOM | Gravity.RIGHT, 24, 168);
        add(f, new Key(a, "START", KeyEvent.KEYCODE_TAB), d, 48, Gravity.TOP | Gravity.RIGHT, 24, 12);
        add(f, new Key(a, "MENU", KeyEvent.KEYCODE_ESCAPE), d, 48, Gravity.TOP | Gravity.CENTER_HORIZONTAL, 0, 12);
        add(f, new Key(a, "TAUNT", KeyEvent.KEYCODE_DPAD_UP), d, 48, Gravity.TOP | Gravity.LEFT, 24, 12);
        root.addView(f, new ViewGroup.LayoutParams(-1, -1));
    }
    static void add(FrameLayout f, View v, float d, int size, int gravity, int x, int y) {
        FrameLayout.LayoutParams p = new FrameLayout.LayoutParams((int) (size * d), (int) (size * d), gravity);
        p.setMargins((int) (x * d), (int) (y * d), (int) (x * d), (int) (y * d));
        f.addView(v, p);
    }
    static class Key extends View {
        final String label;
        final int code;
        final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        Key(Activity a, String label, int code) { super(a); this.label = label; this.code = code; }
        @Override protected void onDraw(Canvas c) {
            float r = getWidth() / 2f;
            p.setColor(isPressed() ? 0x99FFFFFF : 0x44FFFFFF);
            c.drawCircle(r, r, r, p);
            p.setColor(0xDDFFFFFF);
            p.setTextAlign(Paint.Align.CENTER);
            p.setTextSize(r * 0.45f);
            c.drawText(label, r, r * 1.15f, p);
        }
        @Override public boolean onTouchEvent(MotionEvent e) {
            int m = e.getActionMasked();
            if (m == MotionEvent.ACTION_DOWN) { setPressed(true); if (code == KeyEvent.KEYCODE_DPAD_UP) org.libsdl.app.SmashPad.taunt(true); else SDLActivity.onNativeKeyDown(code); }
            if (m == MotionEvent.ACTION_UP || m == MotionEvent.ACTION_CANCEL) { setPressed(false); if (code == KeyEvent.KEYCODE_DPAD_UP) org.libsdl.app.SmashPad.taunt(false); else SDLActivity.onNativeKeyUp(code); }
            invalidate();
            return true;
        }
    }
    static class Stick extends View {
        final int[] codes = { KeyEvent.KEYCODE_A, KeyEvent.KEYCODE_D, KeyEvent.KEYCODE_W, KeyEvent.KEYCODE_S };
        final boolean[] down = new boolean[4];
        final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        float kx, ky;
        Stick(Activity a) { super(a); }
        @Override protected void onDraw(Canvas c) {
            float r = getWidth() / 2f;
            p.setColor(0x33FFFFFF);
            c.drawCircle(r, r, r, p);
            p.setColor(0x88FFFFFF);
            c.drawCircle(r + kx * r * 0.6f, r + ky * r * 0.6f, r * 0.35f, p);
        }
        @Override public boolean onTouchEvent(MotionEvent e) {
            int m = e.getActionMasked();
            boolean up = m == MotionEvent.ACTION_UP || m == MotionEvent.ACTION_CANCEL;
            float r = getWidth() / 2f;
            kx = up ? 0 : Math.max(-1, Math.min(1, (e.getX() - r) / r));
            ky = up ? 0 : Math.max(-1, Math.min(1, (e.getY() - r) / r));
            org.libsdl.app.SmashPad.stick(kx, ky);
            invalidate();
            return true;
        }
    }
}
