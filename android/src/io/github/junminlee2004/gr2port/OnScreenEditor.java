// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.junminlee2004.gr2port;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;

// The on screen controls' layout editor, in the launcher and over the game: the pad with every
// control shown, where a touch picks a control and moves it, and a card that names the picked
// control, sets its size and ends the edit. The card moves by its title, out of a control's way.
// Its controls take no focus, which over the game stays the game's.
final class OnScreenEditor extends FrameLayout implements OnScreenPad.Listener {
    interface Done {
        // The layout the edit made, or null when it was cancelled.
        void onDone(String layout);
    }

    static final int TEXT = Color.WHITE;
    static final int TEXT_DIM = 0xB3FFFFFF;
    static final int CARD = 0xF0101010;
    static final int LINE = 0x40FFFFFF;
    private static final int RIPPLE = 0x33FFFFFF;

    private final OnScreenPad pad;
    private final TextView title;
    private final TextView value;
    private final SeekBar bar;
    private int selected = -1;

    OnScreenEditor(Context context, int background, String layout, int size, final Done done) {
        super(context);
        setBackgroundColor(background);
        // Touches that miss the pad's controls end here.
        setClickable(true);
        pad = new OnScreenPad(context);
        pad.setSize(size);
        pad.setLayout(layout);
        pad.setEditing(true);
        pad.setListener(this);
        addView(pad, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT));

        final LinearLayout card = new LinearLayout(context);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(rounded(CARD, LINE, dp(context, 1), dp(context, 16)));
        card.setPadding(dp(context, 16), dp(context, 10), dp(context, 16), dp(context, 12));
        card.setClickable(true);
        title = label(context, "Edit Layout", 16, TEXT);
        title.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        title.setPadding(0, dp(context, 4), 0, dp(context, 2));
        title.setOnTouchListener(new OnTouchListener() {
            private float fromX;
            private float fromY;

            @Override
            public boolean onTouch(View v, MotionEvent event) {
                if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
                    fromX = card.getTranslationX() - event.getRawX();
                    fromY = card.getTranslationY() - event.getRawY();
                } else if (event.getActionMasked() == MotionEvent.ACTION_MOVE) {
                    card.setTranslationX(fromX + event.getRawX());
                    card.setTranslationY(fromY + event.getRawY());
                }
                return true;
            }
        });
        card.addView(title, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));
        card.addView(label(context, "Drag a control to move it, and this title to move the card.",
            13, TEXT_DIM));

        LinearLayout sizeRow = new LinearLayout(context);
        sizeRow.setOrientation(LinearLayout.HORIZONTAL);
        sizeRow.setPadding(0, dp(context, 10), 0, 0);
        sizeRow.addView(label(context, "Size", 15, TEXT), new LinearLayout.LayoutParams(0,
            ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        value = label(context, "", 15, TEXT_DIM);
        sizeRow.addView(value);
        card.addView(sizeRow);
        bar = slider(context, OnScreenPad.SCALE_HIGH - OnScreenPad.SCALE_LOW);
        bar.setEnabled(false);
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seek, int progress, boolean user) {
                if (user && selected >= 0) {
                    pad.setScale(selected, OnScreenPad.SCALE_LOW + progress);
                    show();
                }
            }

            @Override
            public void onStartTrackingTouch(SeekBar seek) {}

            @Override
            public void onStopTrackingTouch(SeekBar seek) {}
        });
        card.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));

        LinearLayout buttons = new LinearLayout(context);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setPadding(0, dp(context, 10), 0, 0);
        Button reset = button(context, "Reset");
        reset.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                pad.setLayout("");
                show();
            }
        });
        Button cancel = button(context, "Cancel");
        cancel.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                done.onDone(null);
            }
        });
        Button finish = button(context, "Done");
        finish.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                done.onDone(pad.getLayout());
            }
        });
        for (Button each : new Button[] {reset, cancel, finish}) {
            LinearLayout.LayoutParams params =
                new LinearLayout.LayoutParams(0, dp(context, 40), 1);
            params.setMargins(dp(context, 3), 0, dp(context, 3), 0);
            buttons.addView(each, params);
        }
        card.addView(buttons, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));
        addView(card, new LayoutParams(dp(context, 300), ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.CENTER));
        show();
    }

    // The card's title and size for the picked control.
    private void show() {
        title.setText(selected < 0 ? "Edit Layout" : OnScreenPad.NAMES[selected]);
        bar.setEnabled(selected >= 0);
        int scale = selected < 0 ? 100 : pad.getScale(selected);
        bar.setProgress(scale - OnScreenPad.SCALE_LOW);
        value.setText(selected < 0 ? "" : scale + "%");
    }

    @Override
    public void onPad(int buttons, int sticks) {}

    @Override
    public void onFree(int device, int pointer, int action, float x, float y, float pressure) {}

    @Override
    public void onSelect(int control) {
        selected = control;
        show();
    }

    // ---- The look the on screen controls' card and panel share, the launcher's ----

    static int dp(Context context, float value) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, value,
            context.getResources().getDisplayMetrics()));
    }

    static GradientDrawable rounded(int fill, int stroke, int width, float radius) {
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(fill);
        shape.setCornerRadius(radius);
        if (stroke != Color.TRANSPARENT) {
            shape.setStroke(width, stroke);
        }
        return shape;
    }

    static TextView label(Context context, String value, int sp, int color) {
        TextView view = new TextView(context);
        view.setText(value);
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        view.setTextColor(color);
        return view;
    }

    // An outlined button, square cornered.
    static Button button(Context context, String value) {
        Button button = new Button(context);
        button.setText(value);
        button.setAllCaps(false);
        button.setTextColor(TEXT);
        button.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        button.setBackground(new RippleDrawable(ColorStateList.valueOf(RIPPLE),
            rounded(Color.BLACK, Color.WHITE, dp(context, 2), 0),
            rounded(Color.WHITE, Color.TRANSPARENT, 0, 0)));
        button.setStateListAnimator(null);
        button.setPadding(dp(context, 14), 0, dp(context, 14), 0);
        button.setMinWidth(0);
        button.setMinimumWidth(0);
        button.setFocusable(false);
        return button;
    }

    // A white slider of 0 to max.
    static SeekBar slider(Context context, int max) {
        SeekBar bar = new SeekBar(context);
        bar.setMax(max);
        bar.setPadding(dp(context, 8), dp(context, 8), dp(context, 8), dp(context, 6));
        bar.setProgressTintList(ColorStateList.valueOf(Color.WHITE));
        bar.setThumbTintList(ColorStateList.valueOf(Color.WHITE));
        bar.setProgressBackgroundTintList(ColorStateList.valueOf(0x4DFFFFFF));
        bar.setFocusable(false);
        return bar;
    }
}
