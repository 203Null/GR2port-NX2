// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.junminlee2004.gr2port;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

// The window of a build of recompiled mode's libraries, over the game's surface while the game
// waits for them: what is built, the step the build is at, its bar and Cancel, in the look of the
// on screen controls' cards. libmain.so runs the build (src/launcher/android/recompile.cpp) and
// calls the activity, which shows this and passes the steps on. The screen stays on meanwhile.
final class Recompile extends FrameLayout {
    // The bar's length, the build's count of its steps.
    private static final int STEPS = 1000;

    private final TextView step;
    private final ProgressBar bar;
    private volatile boolean cancelled;

    Recompile(Context context, String title) {
        super(context);
        setBackgroundColor(Color.BLACK);
        // Touches end here, not at the game's surface under it.
        setClickable(true);
        setKeepScreenOn(true);

        LinearLayout card = new LinearLayout(context);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(OnScreenEditor.rounded(OnScreenEditor.CARD, OnScreenEditor.LINE,
            OnScreenEditor.dp(context, 1), OnScreenEditor.dp(context, 16)));
        card.setPadding(OnScreenEditor.dp(context, 20), OnScreenEditor.dp(context, 16),
            OnScreenEditor.dp(context, 20), OnScreenEditor.dp(context, 16));
        TextView heading = OnScreenEditor.label(context, title, 18, OnScreenEditor.TEXT);
        heading.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        card.addView(heading);
        step = OnScreenEditor.label(context, "", 14, OnScreenEditor.TEXT_DIM);
        step.setPadding(0, OnScreenEditor.dp(context, 8), 0, OnScreenEditor.dp(context, 12));
        card.addView(step);

        bar = new ProgressBar(context, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(STEPS);
        bar.setIndeterminate(true);
        bar.setProgressTintList(ColorStateList.valueOf(Color.WHITE));
        bar.setProgressBackgroundTintList(ColorStateList.valueOf(0x4DFFFFFF));
        bar.setIndeterminateTintList(ColorStateList.valueOf(Color.WHITE));
        card.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));

        Button cancel = OnScreenEditor.button(context, "Cancel");
        cancel.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                cancelled = true;
            }
        });
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
            OnScreenEditor.dp(context, 120), OnScreenEditor.dp(context, 40));
        params.gravity = Gravity.END;
        params.topMargin = OnScreenEditor.dp(context, 14);
        card.addView(cancel, params);
        addView(card, new LayoutParams(OnScreenEditor.dp(context, 440),
            ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
    }

    // The step the build is at, and how far its bar is of STEPS; below 0, a bar without a length.
    void update(String text, int value) {
        step.setText(text);
        bar.setIndeterminate(value < 0);
        if (value >= 0) {
            bar.setProgress(value);
        }
    }

    // Whether the player pressed Cancel.
    boolean cancelled() {
        return cancelled;
    }
}
