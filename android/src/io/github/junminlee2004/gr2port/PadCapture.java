// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.junminlee2004.gr2port;

import android.app.Dialog;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.ArrayList;
import org.json.JSONArray;
import org.json.JSONObject;

// The launcher's popup that takes a pad button for a function of the game, as the desktop
// launcher's Button Bindings dialog does, in the look of the on screen controls' cards: the next
// button pressed, or two held together for a function that takes two. Clear leaves the function
// without a button; nothing changes on Cancel, on Back or when the countdown ends. It also names
// the pad buttons a binding row shows (src/launcher/android/settings_bridge.cpp).
final class PadCapture extends Dialog {
    interface Done {
        // The buttons by the input config's names, the first held while the second is pressed
        // ("l3,r2"), or none to leave the function without a button.
        void onDone(String inputs);
    }

    private static final int SECONDS = 5;
    // A trigger counts as pressed past half its travel, and a D-pad's direction past half of it.
    private static final float PRESSED = 0.5f;

    // The input config's names of the buttons a layout names, then the back paddles: upper left,
    // upper right, lower left, lower right; and each layout with its names of them, as the desktop
    // launcher's. The face buttons go by position, the rest by their print on that pad.
    private static final String[] ORDER = {"cross", "circle", "square", "triangle", "l1", "r1",
        "l2", "r2", "l3", "r3", "options", "back", "lpaddle_high", "rpaddle_high", "lpaddle_low",
        "rpaddle_low"};
    private static final String[][] LAYOUTS = {
        {"xbox", "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "LS", "RS", "Menu", "View", "P3",
            "P1", "P4", "P2"},
        {"switch", "B", "A", "Y", "X", "L", "R", "ZL", "ZR", "LS", "RS", "+", "−", "GL",
            "GR", "SR", "SL"},
        {"steamdeck", "A", "B", "X", "Y", "L1", "R1", "L2", "R2", "L3", "R3", "Menu", "View",
            "L4", "R4", "L5", "R5"},
        {"steamcontroller", "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Stick", "Right Pad",
            "Start", "Back", "L4", "R4", "L5", "R5"},
        {"playstation", "Cross", "Circle", "Square", "Triangle", "L1", "R1", "L2", "R2", "L3",
            "R3", "OPTIONS", "SHARE", "LB", "RB", "L Fn", "R Fn"},
    };

    private final boolean together;
    private final Done done;
    private final TextView countdown;
    private final Handler handler = new Handler(Looper.getMainLooper());
    // The buttons held now, and a combination's in the order they were pressed.
    private final ArrayList<String> held = new ArrayList<>();
    private final ArrayList<String> pressed = new ArrayList<>();
    private int seconds = SECONDS;
    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            if (--seconds <= 0) {
                cancel();
                return;
            }
            showCountdown();
            handler.postDelayed(this, 1000);
        }
    };

    // If together is true, the popup takes two buttons held together.
    PadCapture(Context context, String function, boolean together, Done done) {
        super(context);
        this.together = together;
        this.done = done;
        requestWindowFeature(Window.FEATURE_NO_TITLE);

        LinearLayout card = new LinearLayout(context);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(OnScreenEditor.rounded(OnScreenEditor.CARD, OnScreenEditor.LINE,
            OnScreenEditor.dp(context, 1), 0));
        card.setPadding(OnScreenEditor.dp(context, 20), OnScreenEditor.dp(context, 16),
            OnScreenEditor.dp(context, 20), OnScreenEditor.dp(context, 16));
        TextView heading = OnScreenEditor.label(context, function, 18, OnScreenEditor.TEXT);
        heading.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        card.addView(heading);
        TextView ask = OnScreenEditor.label(context,
            together ? "Hold two buttons on the controller together."
                     : "Press a button on the controller.",
            14, OnScreenEditor.TEXT_DIM);
        ask.setPadding(0, OnScreenEditor.dp(context, 8), 0, 0);
        card.addView(ask);
        countdown = OnScreenEditor.label(context, "", 14, OnScreenEditor.TEXT_DIM);
        countdown.setPadding(0, OnScreenEditor.dp(context, 4), 0, OnScreenEditor.dp(context, 14));
        card.addView(countdown);

        LinearLayout buttons = new LinearLayout(context);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setGravity(Gravity.END);
        Button clear = OnScreenEditor.button(context, "Clear");
        clear.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                finish("");
            }
        });
        buttons.addView(clear, new LinearLayout.LayoutParams(OnScreenEditor.dp(context, 120),
            OnScreenEditor.dp(context, 40)));
        Button cancel = OnScreenEditor.button(context, "Cancel");
        cancel.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                cancel();
            }
        });
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
            OnScreenEditor.dp(context, 120), OnScreenEditor.dp(context, 40));
        params.leftMargin = OnScreenEditor.dp(context, 8);
        buttons.addView(cancel, params);
        card.addView(buttons, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));
        setContentView(card, new ViewGroup.LayoutParams(OnScreenEditor.dp(context, 440),
            ViewGroup.LayoutParams.WRAP_CONTENT));
        getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
    }

    @Override
    protected void onStart() {
        super.onStart();
        showCountdown();
        handler.postDelayed(tick, 1000);
    }

    @Override
    protected void onStop() {
        handler.removeCallbacks(tick);
        super.onStop();
    }

    private void showCountdown() {
        countdown.setText("Nothing changes in " + seconds + " s.");
    }

    private void finish(String inputs) {
        dismiss();
        done.onDone(inputs);
    }

    // A pad's buttons, and its D-pad where that sends keys. Back and a keyboard's keys go on.
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        String name = name(event);
        if (name == null) {
            return super.dispatchKeyEvent(event);
        }
        if (event.getAction() == KeyEvent.ACTION_DOWN) {
            press(name);
        } else if (event.getAction() == KeyEvent.ACTION_UP) {
            release(name);
        }
        return true;
    }

    // A pad's triggers, and its D-pad where that is a hat.
    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if ((event.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK
                || event.getAction() != MotionEvent.ACTION_MOVE) {
            return super.dispatchGenericMotionEvent(event);
        }
        axis("l2", Math.max(event.getAxisValue(MotionEvent.AXIS_LTRIGGER),
            event.getAxisValue(MotionEvent.AXIS_BRAKE)) > PRESSED);
        axis("r2", Math.max(event.getAxisValue(MotionEvent.AXIS_RTRIGGER),
            event.getAxisValue(MotionEvent.AXIS_GAS)) > PRESSED);
        float x = event.getAxisValue(MotionEvent.AXIS_HAT_X);
        float y = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
        axis("pad_left", x < -PRESSED);
        axis("pad_right", x > PRESSED);
        axis("pad_up", y < -PRESSED);
        axis("pad_down", y > PRESSED);
        return true;
    }

    // A trigger or a hat's direction as it now is, which presses or releases it once.
    private void axis(String name, boolean down) {
        if (down && !held.contains(name) && isShowing()) {
            press(name);
        } else if (!down && held.contains(name)) {
            release(name);
        }
    }

    private void press(String name) {
        if (held.contains(name)) {
            return;
        }
        held.add(name);
        if (!together) {
            finish(name);
        } else if (pressed.size() < 2 && !pressed.contains(name)) {
            pressed.add(name);
        }
    }

    // A combination counts once nothing is held; one button alone is not one.
    private void release(String name) {
        if (!held.remove(name) || !held.isEmpty() || !together || !isShowing()) {
            return;
        }
        if (pressed.size() == 2) {
            finish(pressed.get(0) + "," + pressed.get(1));
        } else {
            pressed.clear();
        }
    }

    // Whether a pad printed as Nintendo's, A on the right and B at the bottom, sends each face
    // button's print: the built-in controls of a Retroid Pocket in their Nintendo layout. The game
    // takes its face buttons by their places, and so does this window.
    private static boolean sendsNintendoPrints(InputDevice device) {
        return device != null && device.getVendorId() == 0x2022 && device.getProductId() == 0x3001;
    }

    // The input config's name of the pad button a key event is of, or null for another key. A is
    // the bottom face button, B the right one, X the left one and Y the top one.
    private static String name(KeyEvent event) {
        boolean prints = sendsNintendoPrints(event.getDevice());
        switch (event.getKeyCode()) {
        case KeyEvent.KEYCODE_BUTTON_A:
            return prints ? "circle" : "cross";
        case KeyEvent.KEYCODE_BUTTON_B:
            return prints ? "cross" : "circle";
        case KeyEvent.KEYCODE_BUTTON_X:
            return prints ? "triangle" : "square";
        case KeyEvent.KEYCODE_BUTTON_Y:
            return prints ? "square" : "triangle";
        case KeyEvent.KEYCODE_BUTTON_L1:
            return "l1";
        case KeyEvent.KEYCODE_BUTTON_R1:
            return "r1";
        case KeyEvent.KEYCODE_BUTTON_L2:
            return "l2";
        case KeyEvent.KEYCODE_BUTTON_R2:
            return "r2";
        case KeyEvent.KEYCODE_BUTTON_THUMBL:
            return "l3";
        case KeyEvent.KEYCODE_BUTTON_THUMBR:
            return "r3";
        case KeyEvent.KEYCODE_BUTTON_START:
            return "options";
        case KeyEvent.KEYCODE_BUTTON_SELECT:
            return "back";
        default:
            break;
        }
        // A keyboard's arrow keys are the same keys as a pad's D-pad.
        if ((event.getSource() & InputDevice.SOURCE_GAMEPAD) != InputDevice.SOURCE_GAMEPAD) {
            return null;
        }
        switch (event.getKeyCode()) {
        case KeyEvent.KEYCODE_DPAD_UP:
            return "pad_up";
        case KeyEvent.KEYCODE_DPAD_DOWN:
            return "pad_down";
        case KeyEvent.KEYCODE_DPAD_LEFT:
            return "pad_left";
        case KeyEvent.KEYCODE_DPAD_RIGHT:
            return "pad_right";
        default:
            return null;
        }
    }

    // A binding row's pad buttons as its layout's prompts name them: the function's button and the
    // back paddles that do it too, or a combination's two; a dash for none.
    static String text(JSONObject row) {
        JSONArray inputs = row.optJSONArray("inputs");
        if (inputs == null || inputs.length() == 0) {
            return "—";
        }
        String[] names = names(row.optString("layout"));
        StringBuilder text = new StringBuilder();
        for (int i = 0; i < inputs.length(); i++) {
            if (i > 0) {
                text.append(row.optBoolean("together") ? " + " : ", ");
            }
            text.append(text(names, inputs.optString(i)));
        }
        return text.toString();
    }

    private static String text(String[] names, String input) {
        for (int i = 0; i < ORDER.length; i++) {
            if (ORDER[i].equals(input)) {
                return names[i + 1];
            }
        }
        switch (input) {
        case "pad_up":
            return "D-pad up";
        case "pad_down":
            return "D-pad down";
        case "pad_left":
            return "D-pad left";
        case "pad_right":
            return "D-pad right";
        default:
            return input;
        }
    }

    // The names of the layout the Button Prompts setting holds. Automatic is the layout of the
    // first pad connected: Nintendo's for the built-in controls of a Retroid Pocket in their
    // Nintendo layout, Xbox for a pad that names itself one, as they do in their Xbox layout.
    // PlayStation's for any other.
    private static String[] names(String setting) {
        String layout = setting;
        if ("auto".equals(setting)) {
            layout = "playstation";
            for (int id : InputDevice.getDeviceIds()) {
                InputDevice device = InputDevice.getDevice(id);
                if (device != null && !device.isVirtual()
                        && (device.getSources() & InputDevice.SOURCE_GAMEPAD)
                            == InputDevice.SOURCE_GAMEPAD) {
                    if (sendsNintendoPrints(device)) {
                        layout = "switch";
                    } else if (device.getName().contains("Xbox")) {
                        layout = "xbox";
                    }
                    break;
                }
            }
        }
        for (String[] names : LAYOUTS) {
            if (names[0].equals(layout)) {
                return names;
            }
        }
        return LAYOUTS[LAYOUTS.length - 1];
    }
}
