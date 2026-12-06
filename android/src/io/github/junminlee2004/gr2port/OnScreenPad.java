// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.junminlee2004.gr2port;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Typeface;
import android.view.DisplayCutout;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;

// The on screen controls' pad: a PlayStation pad's buttons and sticks, drawn in white over what is
// behind the view. While it plays, it tells its listener the pad as the touches leave it and hands
// on the touches that land outside its controls; while it edits, a touch picks a control and moves
// it. The layout holds each control's centre, as a part of the view's width and height, and its
// size; a control the layout does not name takes its place of the default layout, which follows the
// view's size. With a painter the view draws nothing: it gives the painter its controls as sprites
// and tells it which of them show.
final class OnScreenPad extends View {
    interface Listener {
        // The pad now: the buttons held, as the bits of the game's pad, and the sticks a byte each
        // from the left stick's x, 128 at rest.
        void onPad(int buttons, int sticks);

        // A touch outside the controls: MotionEvent's action for one pointer, at x and y from 0 to
        // 1 across the view.
        void onFree(int device, int pointer, int action, float x, float y, float pressure);

        // The control a touch picked while editing.
        void onSelect(int control);
    }

    // Draws the pad in the view's place, from its sprites.
    interface Painter {
        // The sprites changed, and with them what shows.
        void onLook();

        // What shows changed: a button's hold or a stick's nub.
        void onShown();
    }

    static final int DPAD = 0;
    static final int FACE = 1;
    static final int LEFT_STICK = 2;
    static final int RIGHT_STICK = 3;
    static final int L1 = 4;
    static final int L2 = 5;
    static final int R1 = 6;
    static final int R2 = 7;
    static final int L3 = 8;
    static final int R3 = 9;
    static final int SHARE = 10;
    static final int OPTIONS = 11;
    static final int TOUCHPAD = 12;
    static final int COUNT = 13;
    static final int SCALE_LOW = 50;
    static final int SCALE_HIGH = 200;

    static final String[] NAMES = {"D-pad", "Face Buttons", "Left Stick", "Right Stick", "L1", "L2",
        "R1", "R2", "L3", "R3", "SHARE", "OPTIONS", "Touchpad Button"};
    // The controls' names in the layout.
    private static final String[] KEYS = {"dpad", "face", "left_stick", "right_stick", "l1", "l2",
        "r1", "r2", "l3", "r3", "share", "options", "touchpad"};
    // What the buttons show.
    private static final String[] LABELS = {null, null, null, null, "L1", "L2", "R1", "R2", "L3",
        "R3", "SHARE", "OPTIONS", null};

    // The game's pad buttons (OrbisPadButtonDataOffset), and Share, which the game's pad has not.
    private static final int BIT_L3 = 0x2;
    private static final int BIT_R3 = 0x4;
    private static final int BIT_OPTIONS = 0x8;
    private static final int BIT_UP = 0x10;
    private static final int BIT_RIGHT = 0x20;
    private static final int BIT_DOWN = 0x40;
    private static final int BIT_LEFT = 0x80;
    private static final int BIT_L2 = 0x100;
    private static final int BIT_R2 = 0x200;
    private static final int BIT_L1 = 0x400;
    private static final int BIT_R1 = 0x800;
    private static final int BIT_TRIANGLE = 0x1000;
    private static final int BIT_CIRCLE = 0x2000;
    private static final int BIT_CROSS = 0x4000;
    private static final int BIT_SQUARE = 0x8000;
    private static final int BIT_TOUCHPAD = 0x100000;
    private static final int BIT_SHARE = 0x1000000;
    private static final int[] BITS = {0, 0, 0, 0, BIT_L1, BIT_L2, BIT_R1, BIT_R2, BIT_L3, BIT_R3,
        BIT_SHARE, BIT_OPTIONS, BIT_TOUCHPAD};
    // The D-pad's and the face buttons' four, from the top clockwise.
    private static final int[] DPAD_BITS = {BIT_UP, BIT_RIGHT, BIT_DOWN, BIT_LEFT};
    private static final int[] FACE_BITS = {BIT_TRIANGLE, BIT_CIRCLE, BIT_CROSS, BIT_SQUARE};
    private static final float[] AROUND_X = {0, 1, 0, -1};
    private static final float[] AROUND_Y = {-1, 0, 1, 0};
    static final int REST = 0x80808080;

    // Sizes in dp, at a size of 100%. Each control's half width and height, and its corners'
    // radius (0 for a square cornered one, and for the groups and the sticks, which draw their
    // own shapes).
    private static final float[] HALF_WIDTH = {62, 72, 58, 58, 38, 38, 38, 38, 20, 20, 31, 35, 50};
    private static final float[] HALF_HEIGHT = {62, 72, 58, 58, 20, 20, 20, 20, 20, 20, 13, 13, 22};
    private static final float[] CORNER = {0, 0, 0, 0, 0, 0, 0, 0, 20, 20, 13, 13, 10};
    private static final float[] TEXT = {0, 0, 0, 0, 16, 16, 16, 16, 13, 13, 10, 10, 0};
    // A D-pad arm is a square at its offset from the centre; a touch presses the arms it points at
    // from outside the centre's rest to the reach.
    private static final float DPAD_OFFSET = 41;
    private static final float DPAD_ARM = 20;
    private static final float DPAD_REST = 9;
    private static final float DPAD_REACH = 76;
    // A face button is a circle at its offset from the centre. A touch presses each button it is
    // within the radius times the slop of, so one between two buttons presses both.
    private static final float FACE_OFFSET = 46;
    private static final float FACE_RADIUS = 26;
    private static final float FACE_SLOP = 1.3f;
    // A stick's ring, its nub, how far the nub travels for a full tilt and how far around the
    // ring a touch takes the stick.
    private static final float STICK_RADIUS = 58;
    private static final float STICK_NUB = 27;
    private static final float STICK_TRAVEL = 40;
    private static final float STICK_GRAB = 1.2f;
    // How far past a button's edge a touch still presses it.
    private static final float BUTTON_SLOP = 6;
    private static final float LINE = 2.2f;

    // What a pointer that is down does until it lifts.
    private static final int NONE = 0;
    private static final int FREE = 1;
    private static final int BUTTON = 2;
    private static final int STICK = 3; // and STICK + 1 for the right stick
    private static final int POINTERS = 32;

    private final float density;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private Listener listener;

    // The layout: whether it names the control, the centre as a part of the view and the size in
    // percent; and what the view's size makes of it, the centre in pixels and the pixels of a dp.
    private final boolean[] placed = new boolean[COUNT];
    private final float[] partX = new float[COUNT];
    private final float[] partY = new float[COUNT];
    private final int[] scale = new int[COUNT];
    private final float[] centreX = new float[COUNT];
    private final float[] centreY = new float[COUNT];
    private final float[] unit = new float[COUNT];
    private int size = 100;
    private float opacity = 0.5f;
    private Painter painter;
    private final int[] spriteAt = new int[4];

    // The pointers that are down, by their ids: what each does, its touch device and where it is.
    private final int[] roles = new int[POINTERS];
    private final int[] devices = new int[POINTERS];
    private final float[] touchX = new float[POINTERS];
    private final float[] touchY = new float[POINTERS];
    private int buttons;
    private int sticks = REST;
    // The sticks' tilts, -1 to 1, and those update works out.
    private final float[] tiltX = new float[2];
    private final float[] tiltY = new float[2];
    private final float[] newX = new float[2];
    private final float[] newY = new float[2];

    private boolean editing;
    private int selected = -1;
    private int dragged = -1;
    private float dragX;
    private float dragY;

    OnScreenPad(Context context) {
        super(context);
        density = context.getResources().getDisplayMetrics().density;
        fill.setStyle(Paint.Style.FILL);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeJoin(Paint.Join.ROUND);
        line.setStrokeCap(Paint.Cap.ROUND);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        for (int i = 0; i < COUNT; i++) {
            scale[i] = 100;
        }
        setFocusable(false);
    }

    void setListener(Listener to) {
        listener = to;
    }

    // With a painter the view draws nothing itself.
    void setPainter(Painter to) {
        painter = to;
        setWillNotDraw(to != null);
    }

    // The pad's look, or only what it shows when look is false, changed.
    private void changed(boolean look) {
        if (painter == null) {
            invalidate();
        } else if (look) {
            painter.onLook();
        } else {
            painter.onShown();
        }
    }

    // ---- Layout ----

    // Takes a layout as getLayout writes it; an empty one is the default layout.
    void setLayout(String layout) {
        for (int i = 0; i < COUNT; i++) {
            placed[i] = false;
            scale[i] = 100;
        }
        for (String entry : layout.split(";")) {
            int colon = entry.indexOf(':');
            String[] values = colon < 0 ? new String[0] : entry.substring(colon + 1).split(",");
            int control = colon < 0 ? -1 : java.util.Arrays.asList(KEYS).indexOf(
                entry.substring(0, colon));
            if (control < 0 || values.length != 3) {
                continue;
            }
            try {
                partX[control] = Integer.parseInt(values[0]) / 10000f;
                partY[control] = Integer.parseInt(values[1]) / 10000f;
                scale[control] =
                    Math.max(SCALE_LOW, Math.min(SCALE_HIGH, Integer.parseInt(values[2])));
                placed[control] = true;
            } catch (NumberFormatException e) {
                // The control keeps its default place.
            }
        }
        place();
    }

    // The layout with every control where it now is; empty for the default layout.
    String getLayout() {
        if (isDefaultLayout() || getWidth() == 0 || getHeight() == 0) {
            return "";
        }
        StringBuilder layout = new StringBuilder();
        for (int i = 0; i < COUNT; i++) {
            if (i > 0) {
                layout.append(';');
            }
            layout.append(KEYS[i]).append(':')
                .append(Math.round(centreX[i] / getWidth() * 10000f)).append(',')
                .append(Math.round(centreY[i] / getHeight() * 10000f)).append(',')
                .append(scale[i]);
        }
        return layout.toString();
    }

    // Whether the controls are where the default layout puts them.
    private boolean isDefaultLayout() {
        for (int i = 0; i < COUNT; i++) {
            if (placed[i] || scale[i] != 100) {
                return false;
            }
        }
        return true;
    }

    void setSize(int percent) {
        size = percent;
        place();
    }

    // How opaque the controls are while the pad plays, 0 to 1.
    void setOpacity(float to) {
        opacity = to;
        changed(true);
    }

    void setEditing(boolean on) {
        release();
        editing = on;
        selected = -1;
        dragged = -1;
        invalidate();
    }

    int getScale(int control) {
        return scale[control];
    }

    // While editing: the control's size in percent, about where it is.
    void setScale(int control, int percent) {
        scale[control] = percent;
        place();
    }

    // The places and the sizes of the layout's values and the view's size.
    private void place() {
        float width = getWidth();
        float height = getHeight();
        float left = 0;
        float top = 0;
        float right = width;
        float bottom = height;
        WindowInsets insets = getRootWindowInsets();
        DisplayCutout cutout = insets != null ? insets.getDisplayCutout() : null;
        if (cutout != null) {
            left += cutout.getSafeInsetLeft();
            top += cutout.getSafeInsetTop();
            right -= cutout.getSafeInsetRight();
            bottom -= cutout.getSafeInsetBottom();
        }
        // The default layout, a DualShock's: the D-pad and the face buttons at the sides with the
        // sticks inside and below them, the shoulders at the top corners, and Share, the touchpad's
        // button and Options along the top, around the middle. Its distances grow with the size.
        float u = density * size / 100f;
        float middle = (left + right) / 2;
        float[] x = {left + 100 * u, right - 100 * u, left + 240 * u, right - 240 * u,
            left + 60 * u, left + 60 * u, right - 60 * u, right - 60 * u, middle - 36 * u,
            middle + 36 * u, middle - 100 * u, middle + 104 * u, middle};
        float[] y = {bottom - 170 * u, bottom - 170 * u, bottom - 86 * u, bottom - 86 * u,
            top + 78 * u, top + 30 * u, top + 78 * u, top + 30 * u, bottom - 32 * u,
            bottom - 32 * u, top + 34 * u, top + 34 * u, top + 48 * u};
        for (int i = 0; i < COUNT; i++) {
            unit[i] = u * scale[i] / 100f;
            centreX[i] = Math.max(0, Math.min(width, placed[i] ? partX[i] * width : x[i]));
            centreY[i] = Math.max(0, Math.min(height, placed[i] ? partY[i] * height : y[i]));
        }
        changed(true);
    }

    // Makes the layout name every control where it now is, so that a change to one leaves the
    // others in place.
    private void keepPlaces() {
        if (getWidth() == 0 || getHeight() == 0) {
            return;
        }
        for (int i = 0; i < COUNT; i++) {
            placed[i] = true;
            partX[i] = centreX[i] / getWidth();
            partY[i] = centreY[i] / getHeight();
        }
    }

    @Override
    protected void onSizeChanged(int width, int height, int oldWidth, int oldHeight) {
        super.onSizeChanged(width, height, oldWidth, oldHeight);
        place();
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        place();
    }

    // ---- Touches ----

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (editing) {
            edit(event);
            return true;
        }
        int action = event.getActionMasked();
        int index = event.getActionIndex();
        switch (action) {
        case MotionEvent.ACTION_DOWN:
        case MotionEvent.ACTION_POINTER_DOWN: {
            int id = event.getPointerId(index);
            if (id >= 0 && id < POINTERS) {
                touchX[id] = event.getX(index);
                touchY[id] = event.getY(index);
                devices[id] = event.getDeviceId();
                roles[id] = roleAt(touchX[id], touchY[id]);
                hand(event, index, MotionEvent.ACTION_DOWN);
            }
            break;
        }
        case MotionEvent.ACTION_MOVE:
            for (int i = 0; i < event.getPointerCount(); i++) {
                int id = event.getPointerId(i);
                if (id >= 0 && id < POINTERS && roles[id] != NONE) {
                    touchX[id] = event.getX(i);
                    touchY[id] = event.getY(i);
                    hand(event, i, MotionEvent.ACTION_MOVE);
                }
            }
            break;
        case MotionEvent.ACTION_UP:
        case MotionEvent.ACTION_POINTER_UP: {
            int id = event.getPointerId(index);
            if (id >= 0 && id < POINTERS) {
                hand(event, index, MotionEvent.ACTION_UP);
                roles[id] = NONE;
            }
            break;
        }
        case MotionEvent.ACTION_CANCEL:
            for (int i = 0; i < event.getPointerCount(); i++) {
                hand(event, i, MotionEvent.ACTION_CANCEL);
            }
            java.util.Arrays.fill(roles, NONE);
            break;
        default:
            break;
        }
        update();
        return true;
    }

    // Hands a pointer that is outside the controls on to the listener.
    private void hand(MotionEvent event, int index, int action) {
        int id = event.getPointerId(index);
        if (id < 0 || id >= POINTERS || roles[id] != FREE || listener == null) {
            return;
        }
        float x = getWidth() > 1 ? event.getX(index) / (getWidth() - 1) : 0.5f;
        float y = getHeight() > 1 ? event.getY(index) / (getHeight() - 1) : 0.5f;
        listener.onFree(event.getDeviceId(), id, action, x, y,
            Math.min(event.getPressure(index), 1f));
    }

    // What a pointer that goes down at x, y does: a stick that no pointer holds takes it, a button
    // or a group's place makes it press the buttons it is on as it moves, and elsewhere it is free.
    private int roleAt(float x, float y) {
        for (int stick = 0; stick < 2; stick++) {
            int control = LEFT_STICK + stick;
            boolean held = false;
            for (int role : roles) {
                held |= role == STICK + stick;
            }
            if (!held && Math.hypot(x - centreX[control], y - centreY[control])
                    <= STICK_RADIUS * STICK_GRAB * unit[control]) {
                return STICK + stick;
            }
        }
        if (buttonsAt(x, y) != 0) {
            return BUTTON;
        }
        for (int group = DPAD; group <= FACE; group++) {
            if (Math.abs(x - centreX[group]) <= HALF_WIDTH[group] * unit[group]
                    && Math.abs(y - centreY[group]) <= HALF_HEIGHT[group] * unit[group]) {
                return BUTTON;
            }
        }
        return FREE;
    }

    // The buttons a touch at x, y presses.
    private int buttonsAt(float x, float y) {
        int pressed = 0;
        float dx = x - centreX[DPAD];
        float dy = y - centreY[DPAD];
        double distance = Math.hypot(dx, dy);
        if (distance >= DPAD_REST * unit[DPAD] && distance <= DPAD_REACH * unit[DPAD]) {
            // Eight ways: each arm for the three eighths of a turn about it.
            int eighth = (int) Math.floor(Math.toDegrees(Math.atan2(dx, -dy)) / 45.0 + 0.5) & 7;
            pressed |= DPAD_BITS[(eighth + 1) / 2 & 3];
            if ((eighth & 1) != 0) {
                pressed |= DPAD_BITS[eighth / 2];
            }
        }
        float reach = FACE_RADIUS * FACE_SLOP * unit[FACE];
        for (int i = 0; i < 4; i++) {
            float bx = centreX[FACE] + AROUND_X[i] * FACE_OFFSET * unit[FACE];
            float by = centreY[FACE] + AROUND_Y[i] * FACE_OFFSET * unit[FACE];
            if (Math.hypot(x - bx, y - by) <= reach) {
                pressed |= FACE_BITS[i];
            }
        }
        for (int i = L1; i < COUNT; i++) {
            float slop = BUTTON_SLOP * unit[i];
            if (Math.abs(x - centreX[i]) <= HALF_WIDTH[i] * unit[i] + slop
                    && Math.abs(y - centreY[i]) <= HALF_HEIGHT[i] * unit[i] + slop) {
                pressed |= BITS[i];
            }
        }
        return pressed;
    }

    // The pad of the pointers that are down; tells the listener when it changed.
    private void update() {
        int pressed = 0;
        float[] x = newX;
        float[] y = newY;
        x[0] = x[1] = y[0] = y[1] = 0f;
        for (int id = 0; id < POINTERS; id++) {
            if (roles[id] == BUTTON) {
                pressed |= buttonsAt(touchX[id], touchY[id]);
            } else if (roles[id] >= STICK) {
                int stick = roles[id] - STICK;
                int control = LEFT_STICK + stick;
                float travel = STICK_TRAVEL * unit[control];
                float dx = (touchX[id] - centreX[control]) / travel;
                float dy = (touchY[id] - centreY[control]) / travel;
                float length = Math.max(1f, (float) Math.hypot(dx, dy));
                x[stick] = dx / length;
                y[stick] = dy / length;
            }
        }
        int moved = 0;
        for (int stick = 0; stick < 2; stick++) {
            moved |= axis(x[stick]) << (16 * stick) | axis(y[stick]) << (16 * stick + 8);
        }
        boolean drawn = pressed != buttons || x[0] != tiltX[0] || y[0] != tiltY[0]
            || x[1] != tiltX[1] || y[1] != tiltY[1];
        boolean changed = pressed != buttons || moved != sticks;
        buttons = pressed;
        sticks = moved;
        System.arraycopy(x, 0, tiltX, 0, 2);
        System.arraycopy(y, 0, tiltY, 0, 2);
        if (changed && listener != null) {
            listener.onPad(buttons, sticks);
        }
        if (drawn) {
            changed(false);
        }
    }

    // A tilt of -1 to 1 as the pad's byte.
    private static int axis(float tilt) {
        return Math.max(0, Math.min(255, 128 + Math.round(tilt * 127f)));
    }

    // Lets go of every button and stick, and of the touches outside them.
    void release() {
        for (int id = 0; id < POINTERS; id++) {
            if (roles[id] == FREE && listener != null) {
                listener.onFree(devices[id], id, MotionEvent.ACTION_CANCEL, 0.5f, 0.5f, 0f);
            }
            roles[id] = NONE;
        }
        update();
    }

    // While editing: a touch picks the control it is on, the nearest centre first, and moves it.
    private void edit(MotionEvent event) {
        float x = event.getX();
        float y = event.getY();
        switch (event.getActionMasked()) {
        case MotionEvent.ACTION_DOWN: {
            int picked = -1;
            double nearest = Double.MAX_VALUE;
            for (int i = 0; i < COUNT; i++) {
                float slop = BUTTON_SLOP * unit[i];
                double distance = Math.hypot(x - centreX[i], y - centreY[i]);
                if (Math.abs(x - centreX[i]) <= HALF_WIDTH[i] * unit[i] + slop
                        && Math.abs(y - centreY[i]) <= HALF_HEIGHT[i] * unit[i] + slop
                        && distance < nearest) {
                    picked = i;
                    nearest = distance;
                }
            }
            dragged = picked;
            if (picked >= 0) {
                selected = picked;
                dragX = centreX[picked] - x;
                dragY = centreY[picked] - y;
                if (listener != null) {
                    listener.onSelect(picked);
                }
                invalidate();
            }
            break;
        }
        case MotionEvent.ACTION_MOVE:
            if (dragged >= 0 && getWidth() > 0 && getHeight() > 0) {
                keepPlaces();
                partX[dragged] = Math.max(0f, Math.min(1f, (x + dragX) / getWidth()));
                partY[dragged] = Math.max(0f, Math.min(1f, (y + dragY) / getHeight()));
                place();
            }
            break;
        case MotionEvent.ACTION_UP:
        case MotionEvent.ACTION_CANCEL:
            dragged = -1;
            break;
        default:
            break;
        }
    }

    // ---- Drawing ----

    @Override
    protected void onDraw(Canvas canvas) {
        if (painter != null) {
            return;
        }
        float alpha = editing ? 1f : opacity;
        for (int i = 0; i < 4; i++) {
            arm(canvas, i, (buttons & DPAD_BITS[i]) != 0, alpha);
        }
        for (int i = 0; i < 4; i++) {
            face(canvas, i, (buttons & FACE_BITS[i]) != 0, alpha);
        }
        for (int stick = 0; stick < 2; stick++) {
            ring(canvas, stick, alpha);
            nub(canvas, stick, tiltX[stick], tiltY[stick], held(stick), alpha);
        }
        for (int i = L1; i < COUNT; i++) {
            button(canvas, i, (buttons & BITS[i]) != 0, alpha);
        }
        if (editing && selected >= 0) {
            float s = unit[selected];
            float margin = 8 * density;
            line.setColor(Color.WHITE);
            line.setStrokeWidth(1.5f * density);
            canvas.drawRect(centreX[selected] - HALF_WIDTH[selected] * s - margin,
                centreY[selected] - HALF_HEIGHT[selected] * s - margin,
                centreX[selected] + HALF_WIDTH[selected] * s + margin,
                centreY[selected] + HALF_HEIGHT[selected] * s + margin, line);
        }
    }

    // Whether a pointer holds the stick.
    private boolean held(int stick) {
        boolean held = false;
        for (int role : roles) {
            held |= role == STICK + stick;
        }
        return held;
    }

    // One of the D-pad's arms, with an arrow that points out of the centre.
    private void arm(Canvas canvas, int i, boolean held, float alpha) {
        float u = unit[DPAD];
        float x = centreX[DPAD] + AROUND_X[i] * DPAD_OFFSET * u;
        float y = centreY[DPAD] + AROUND_Y[i] * DPAD_OFFSET * u;
        box(canvas, x, y, DPAD_ARM * u, DPAD_ARM * u, 0, held, alpha, u);
        float tip = 9 * u;
        path.rewind();
        path.moveTo(x + AROUND_X[i] * tip, y + AROUND_Y[i] * tip);
        path.lineTo(x - AROUND_X[i] * tip * 0.5f + AROUND_Y[i] * tip,
            y - AROUND_Y[i] * tip * 0.5f + AROUND_X[i] * tip);
        path.lineTo(x - AROUND_X[i] * tip * 0.5f - AROUND_Y[i] * tip,
            y - AROUND_Y[i] * tip * 0.5f - AROUND_X[i] * tip);
        path.close();
        fill.setColor(white(alpha));
        canvas.drawPath(path, fill);
    }

    // One of the face buttons.
    private void face(Canvas canvas, int i, boolean held, float alpha) {
        float u = unit[FACE];
        float x = centreX[FACE] + AROUND_X[i] * FACE_OFFSET * u;
        float y = centreY[FACE] + AROUND_Y[i] * FACE_OFFSET * u;
        float radius = FACE_RADIUS * u;
        box(canvas, x, y, radius, radius, radius, held, alpha, u);
        symbol(canvas, i, x, y, radius, alpha, u);
    }

    // A stick's ring.
    private void ring(Canvas canvas, int stick, float alpha) {
        int control = LEFT_STICK + stick;
        float u = unit[control];
        float radius = STICK_RADIUS * u;
        box(canvas, centreX[control], centreY[control], radius, radius, radius, false, alpha, u);
    }

    // A stick's nub, as far out of the ring's centre as the tilt.
    private void nub(Canvas canvas, int stick, float x, float y, boolean held, float alpha) {
        int control = LEFT_STICK + stick;
        float u = unit[control];
        fill.setColor(white(alpha * (held ? 0.75f : 0.45f)));
        canvas.drawCircle(centreX[control] + x * STICK_TRAVEL * u,
            centreY[control] + y * STICK_TRAVEL * u, STICK_NUB * u, fill);
    }

    // One of the buttons from L1 on. The touchpad's button shows the touchpad's outline, with its
    // ridge.
    private void button(Canvas canvas, int i, boolean held, float alpha) {
        float u = unit[i];
        box(canvas, centreX[i], centreY[i], HALF_WIDTH[i] * u, HALF_HEIGHT[i] * u, CORNER[i] * u,
            held, alpha, u);
        if (LABELS[i] != null) {
            text.setColor(white(alpha));
            text.setTextSize(TEXT[i] * u);
            canvas.drawText(LABELS[i], centreX[i],
                centreY[i] - (text.ascent() + text.descent()) / 2, text);
        }
        if (i == TOUCHPAD) {
            line.setColor(white(alpha * 0.6f));
            line.setStrokeWidth(LINE * 0.7f * u);
            canvas.drawLine(centreX[i] - 30 * u, centreY[i] - 12 * u, centreX[i] + 30 * u,
                centreY[i] - 12 * u, line);
        }
    }

    // ---- Sprites ----

    // The pad in the pieces a painter draws it from, in the order they are drawn: each of the
    // D-pad's arms and then of the face buttons at rest and held, the sticks' rings, each nub at
    // rest and held, and each button from L1 on at rest and held.
    static final int SPRITES = 40;
    private static final int SPRITE_FACE = 8;
    private static final int SPRITE_RING = 16;
    private static final int SPRITE_NUB = 18;
    private static final int SPRITE_BUTTON = 22;

    // A sprite's box in the view, in whole pixels: its left, top, width and height. A nub's is
    // where the nub rests.
    void spriteBox(int sprite, int[] box) {
        int control;
        float x;
        float y;
        float halfWidth;
        float halfHeight;
        if (sprite < SPRITE_RING) {
            control = sprite < SPRITE_FACE ? DPAD : FACE;
            int i = sprite / 2 & 3;
            float offset = (control == DPAD ? DPAD_OFFSET : FACE_OFFSET) * unit[control];
            x = centreX[control] + AROUND_X[i] * offset;
            y = centreY[control] + AROUND_Y[i] * offset;
            halfWidth = halfHeight = (control == DPAD ? DPAD_ARM : FACE_RADIUS) * unit[control];
        } else if (sprite < SPRITE_BUTTON) {
            control = LEFT_STICK + (sprite < SPRITE_NUB ? sprite - SPRITE_RING
                                                         : (sprite - SPRITE_NUB) / 2);
            x = centreX[control];
            y = centreY[control];
            halfWidth = halfHeight =
                (sprite < SPRITE_NUB ? STICK_RADIUS : STICK_NUB) * unit[control];
        } else {
            control = L1 + (sprite - SPRITE_BUTTON) / 2;
            x = centreX[control];
            y = centreY[control];
            halfWidth = HALF_WIDTH[control] * unit[control];
            halfHeight = HALF_HEIGHT[control] * unit[control];
        }
        // The outline's half past the shape, and its soft edge.
        float margin = LINE * unit[control] / 2 + 2;
        box[0] = (int) Math.floor(x - halfWidth - margin);
        box[1] = (int) Math.floor(y - halfHeight - margin);
        box[2] = (int) Math.ceil(x + halfWidth + margin) - box[0];
        box[3] = (int) Math.ceil(y + halfHeight + margin) - box[1];
    }

    // Draws a sprite where its box is in the view, as opaque as the setting.
    void drawSprite(Canvas canvas, int sprite) {
        if (sprite < SPRITE_FACE) {
            arm(canvas, sprite / 2, (sprite & 1) != 0, opacity);
        } else if (sprite < SPRITE_RING) {
            face(canvas, (sprite - SPRITE_FACE) / 2, (sprite & 1) != 0, opacity);
        } else if (sprite < SPRITE_NUB) {
            ring(canvas, sprite - SPRITE_RING, opacity);
        } else if (sprite < SPRITE_BUTTON) {
            nub(canvas, (sprite - SPRITE_NUB) / 2, 0f, 0f, (sprite & 1) != 0, opacity);
        } else {
            button(canvas, L1 + (sprite - SPRITE_BUTTON) / 2, (sprite & 1) != 0, opacity);
        }
    }

    // The sprites the pad shows now: writes each one's number and where its box's left top corner
    // is in the view, in the order they are drawn, and returns their count. A nub goes out of its
    // ring's centre by whole pixels, which keeps its sprite's pixels as they were drawn.
    int showing(int[] out) {
        int count = 0;
        for (int i = 0; i < 4; i++) {
            count = show(out, count, i * 2 + ((buttons & DPAD_BITS[i]) != 0 ? 1 : 0), 0f, 0f);
        }
        for (int i = 0; i < 4; i++) {
            count = show(out, count, SPRITE_FACE + i * 2 + ((buttons & FACE_BITS[i]) != 0 ? 1 : 0),
                0f, 0f);
        }
        for (int stick = 0; stick < 2; stick++) {
            float travel = STICK_TRAVEL * unit[LEFT_STICK + stick];
            count = show(out, count, SPRITE_RING + stick, 0f, 0f);
            count = show(out, count, SPRITE_NUB + stick * 2 + (held(stick) ? 1 : 0),
                tiltX[stick] * travel, tiltY[stick] * travel);
        }
        for (int i = L1; i < COUNT; i++) {
            count = show(out, count,
                SPRITE_BUTTON + (i - L1) * 2 + ((buttons & BITS[i]) != 0 ? 1 : 0), 0f, 0f);
        }
        return count;
    }

    private int show(int[] out, int count, int sprite, float x, float y) {
        spriteBox(sprite, spriteAt);
        out[count * 3] = sprite;
        out[count * 3 + 1] = spriteAt[0] + Math.round(x);
        out[count * 3 + 2] = spriteAt[1] + Math.round(y);
        return count + 1;
    }

    private static int white(float alpha) {
        return Color.argb(Math.round(Math.max(0f, Math.min(1f, alpha)) * 255f), 255, 255, 255);
    }

    // A control's shape about x, y: dark under a white outline, so that it shows over a dark
    // picture and a bright one, and white while it is held.
    private void box(Canvas canvas, float x, float y, float halfWidth, float halfHeight,
        float corner, boolean held, float alpha, float u) {
        fill.setColor(held ? white(alpha * 0.6f)
                           : Color.argb(Math.round(alpha * 0.3f * 255f), 0, 0, 0));
        canvas.drawRoundRect(x - halfWidth, y - halfHeight, x + halfWidth, y + halfHeight, corner,
            corner, fill);
        line.setColor(white(alpha * 0.9f));
        line.setStrokeWidth(LINE * u);
        canvas.drawRoundRect(x - halfWidth, y - halfHeight, x + halfWidth, y + halfHeight, corner,
            corner, line);
    }

    // A face button's symbol: the triangle, the circle, the cross and the square.
    private void symbol(Canvas canvas, int which, float x, float y, float radius, float alpha,
        float u) {
        line.setColor(white(alpha));
        line.setStrokeWidth(LINE * 1.2f * u);
        float reach = radius * 0.42f;
        switch (which) {
        case 0: {
            float out = radius * 0.52f;
            path.rewind();
            path.moveTo(x, y - out);
            path.lineTo(x + out * 0.866f, y + out * 0.5f);
            path.lineTo(x - out * 0.866f, y + out * 0.5f);
            path.close();
            canvas.drawPath(path, line);
            break;
        }
        case 1:
            canvas.drawCircle(x, y, radius * 0.45f, line);
            break;
        case 2:
            canvas.drawLine(x - reach, y - reach, x + reach, y + reach, line);
            canvas.drawLine(x - reach, y + reach, x + reach, y - reach, line);
            break;
        default:
            canvas.drawRect(x - reach, y - reach, x + reach, y + reach, line);
            break;
        }
    }
}
