// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.junminlee2004.gr2port;

import android.animation.ValueAnimator;
import android.app.Activity;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.ContextThemeWrapper;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;
import java.nio.charset.StandardCharsets;
import org.json.JSONException;
import org.json.JSONObject;
import org.libsdl.app.SDLActivity;

// The on screen controls over the game: the pad, which plays player 1's pad and leaves the touches
// outside its controls to the game as its touchpad's, and at the top edge's middle a triangle that
// opens a drawer with the way to the controls' settings. The controls and the triangle hide once
// the screen has gone untouched for the setting's time, and a touch shows them again. The
// settings' panel and the layout's editor are views of this layer: a window of their own would
// take the focus, at which SDL pauses the game. They take no focus either, which stays the game's
// for its pads.
//
// The game draws the pad and the closed triangle itself, in its own picture, from a sheet of
// sprites that this layer makes with the views' own drawing. Drawn as views they were a picture
// of their own over the game's, and each of their changes, a stick's nub that follows a thumb,
// put that on the screen between two of the game's frames. A frame rate counter that counts the
// screen's updates, as the Retroid Pocket's own does, showed those as frames: 70 for a game at 30.
// So this layer draws nothing while the game is played; it draws the open drawer, the panel and
// the editor.
final class OnScreenControls extends FrameLayout
    implements OnScreenPad.Listener, OnScreenPad.Painter {
    private static final String TAG = "GR2port";
    // The settings' bounds (settings.h).
    private static final int SIZE_LOW = 50;
    private static final int SIZE_HIGH = 200;
    private static final int OPACITY_LOW = 10;
    private static final int HIDE_HIGH = 60;

    private static native byte[] nativeSettings();
    private static native boolean nativeChange(boolean on, int size, int opacity, int hideAfter,
        byte[] layout);
    private static native void nativePad(int buttons, int sticks);
    private static native void nativeSheet(int[] pixels, int width, int height);
    private static native void nativeShow(int[] sprites, int count, float alpha, int width,
        int height);

    private interface Setter {
        void set(int value);
    }

    private boolean on;
    private int size;
    private int opacity;
    private int hideAfter;
    private String layout;

    private final OnScreenPad pad;
    private final LinearLayout top;
    private final Button drawer;
    private final Handle handle;
    private View panel;
    private View editor;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable hide = new Runnable() {
        @Override
        public void run() {
            fadeTo(0f);
        }
    };
    private ValueAnimator fading;
    private float fade = 1f;
    private float fadeEnd = 1f;
    private boolean touched;
    // Whether the touch that is down showed the controls again.
    private boolean woke;

    // Adds the controls over the game's surface, in the game's layout, when the settings have
    // them on. surface takes the touches of a mouse and a pen, as it did.
    static void attach(Activity activity, ViewGroup layout, View surface,
        View.OnTouchListener surfaceTouch) {
        JSONObject settings = null;
        try {
            byte[] bytes = nativeSettings();
            if (bytes != null) {
                settings = new JSONObject(new String(bytes, StandardCharsets.UTF_8));
            }
        } catch (JSONException e) {
            Log.e(TAG, "Unreadable on screen controls' settings", e);
        }
        if (settings == null || !settings.optBoolean("on")) {
            return;
        }
        // Without this flag the window draws the navigation bar's background itself, black and
        // over its every view, and it went on drawing it where the bar was after the game had
        // hidden the bar. The game's surface alone hides that, as the window is then not drawn
        // over it at all; under these controls it was a black band along the screen's bottom.
        activity.getWindow().addFlags(WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS);
        layout.addView(new OnScreenControls(activity, settings, surface, surfaceTouch),
            new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
    }

    private OnScreenControls(Context context, JSONObject settings, final View surface,
        final View.OnTouchListener surfaceTouch) {
        super(context);
        on = true;
        size = settings.optInt("size", 100);
        opacity = settings.optInt("opacity", 50);
        hideAfter = settings.optInt("hide_after", 10);
        layout = settings.optString("layout");
        setFocusable(false);

        pad = new OnScreenPad(context);
        pad.setPainter(this);
        pad.setSize(size);
        pad.setOpacity(opacity / 100f);
        pad.setLayout(layout);
        pad.setListener(this);
        // A mouse's and a pen's touches are the surface's, as without the controls.
        pad.setOnTouchListener(new OnTouchListener() {
            @Override
            public boolean onTouch(View v, MotionEvent event) {
                int tool = event.getToolType(0);
                return tool != MotionEvent.TOOL_TYPE_FINGER && tool != MotionEvent.TOOL_TYPE_UNKNOWN
                    && surfaceTouch.onTouch(surface, event);
            }
        });
        addView(pad, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT));

        top = new LinearLayout(context);
        top.setOrientation(LinearLayout.VERTICAL);
        top.setGravity(Gravity.CENTER_HORIZONTAL);
        drawer = OnScreenEditor.button(context, "On Screen Controls");
        drawer.setVisibility(GONE);
        drawer.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                openPanel();
            }
        });
        LinearLayout.LayoutParams drawerParams = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, OnScreenEditor.dp(context, 44));
        drawerParams.topMargin = OnScreenEditor.dp(context, 10);
        top.addView(drawer, drawerParams);
        handle = new Handle(context);
        handle.setOpacity(opacity / 100f);
        handle.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                // The touch that shows the hidden controls again opens nothing.
                if (!woke) {
                    setDrawer(drawer.getVisibility() != VISIBLE);
                }
            }
        });
        top.addView(handle, new LinearLayout.LayoutParams(
            OnScreenEditor.dp(context, HANDLE_WIDTH), OnScreenEditor.dp(context, HANDLE_HEIGHT)));
        addView(top, new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.CENTER_HORIZONTAL));
        show();
        schedule();
    }

    // ---- The pad ----

    // The shortest press the game is given, in ms. The game reads its pad once a frame, every
    // 33 ms at its 30 fps, so a quick tap that began and ended between two reads never happened
    // for it: of presses 20 ms long it missed two in six, of those 40 ms long none.
    private static final long SHORTEST_PRESS = 40;
    private final long[] pressedAt = new long[Integer.SIZE];
    // The buttons under the touches, and the pad the game has.
    private int touching;
    private int held;
    private int sticks = OnScreenPad.REST;
    private int heldSticks = OnScreenPad.REST;
    private final Runnable release = new Runnable() {
        @Override
        public void run() {
            send();
        }
    };

    @Override
    public void onPad(int buttons, int sticks) {
        long now = SystemClock.uptimeMillis();
        for (int bits = buttons & ~touching; bits != 0; bits &= bits - 1) {
            pressedAt[Integer.numberOfTrailingZeros(bits)] = now;
        }
        touching = buttons;
        this.sticks = sticks;
        send();
    }

    // Gives the game the pad: the buttons under the touches, and those let go of before their
    // press was SHORTEST_PRESS long, which stay held until it is.
    private void send() {
        long now = SystemClock.uptimeMillis();
        int buttons = touching;
        long wait = Long.MAX_VALUE;
        for (int bits = held & ~touching; bits != 0; bits &= bits - 1) {
            int bit = Integer.numberOfTrailingZeros(bits);
            long left = pressedAt[bit] + SHORTEST_PRESS - now;
            if (left > 0) {
                buttons |= 1 << bit;
                wait = Math.min(wait, left);
            }
        }
        handler.removeCallbacks(release);
        if (wait != Long.MAX_VALUE) {
            handler.postDelayed(release, wait);
        }
        if (buttons != held || sticks != heldSticks) {
            held = buttons;
            heldSticks = sticks;
            nativePad(buttons, sticks);
        }
    }

    @Override
    public void onFree(int device, int pointer, int action, float x, float y, float pressure) {
        SDLActivity.onNativeTouch(device, pointer, action, x, y, pressure);
    }

    @Override
    public void onSelect(int control) {}

    // ---- Hiding ----

    // Every touch of the screen shows the controls; the time to hide them runs from its end.
    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            touched = true;
            woke = fadeEnd == 0f;
            handler.removeCallbacks(hide);
            fadeTo(1f);
        } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
            touched = false;
            schedule();
        }
        return super.dispatchTouchEvent(event);
    }

    // Starts the time after which the controls hide, while the screen is untouched and neither the
    // panel nor the editor is open.
    private void schedule() {
        handler.removeCallbacks(hide);
        if (hideAfter > 0 && !touched && panel == null && editor == null) {
            handler.postDelayed(hide, hideAfter * 1000L);
        }
    }

    private void fadeTo(float end) {
        if (end == fadeEnd) {
            return;
        }
        fadeEnd = end;
        if (end == 0f) {
            setDrawer(false);
        }
        if (fading != null) {
            fading.cancel();
        }
        fading = ValueAnimator.ofFloat(fade, end);
        fading.setDuration(end == 0f ? 300 : 120);
        fading.addUpdateListener(new ValueAnimator.AnimatorUpdateListener() {
            @Override
            public void onAnimationUpdate(ValueAnimator animation) {
                fade = (Float) animation.getAnimatedValue();
                show();
            }
        });
        fading.start();
    }

    private void setDrawer(boolean open) {
        drawer.setVisibility(open ? VISIBLE : GONE);
        handle.setOpen(open);
        show();
    }

    @Override
    protected void onDetachedFromWindow() {
        super.onDetachedFromWindow();
        handler.removeCallbacks(hide);
        handler.removeCallbacks(makeSheet);
        sheetDue = false;
        sheetMade = false;
        nativeSheet(null, 0, 0);
        nativeShow(null, 0, 0f, 0, 0);
    }

    // ---- The game's picture of the controls ----

    // The triangle's view, in dp.
    private static final int HANDLE_WIDTH = 76;
    private static final int HANDLE_HEIGHT = 32;
    // The sprites: the pad's, then the closed triangle. Where each is in the sheet, its size, and
    // for a sprite that shows where it goes in this layer.
    private static final int SPRITES = OnScreenPad.SPRITES + 1;
    private final int[] sheetX = new int[SPRITES];
    private final int[] sheetY = new int[SPRITES];
    private final int[] sheetWidth = new int[SPRITES];
    private final int[] sheetHeight = new int[SPRITES];
    private final int[] padShows = new int[OnScreenPad.SPRITES * 3];
    private final int[] shows = new int[SPRITES * 6];
    private final int[] box = new int[4];
    private boolean sheetDue;
    private boolean sheetMade;
    private final Runnable makeSheet = new Runnable() {
        @Override
        public void run() {
            sheet();
        }
    };

    // One sheet for the changes of one turn of the thread: a slider's move sets more than one.
    @Override
    public void onLook() {
        if (!sheetDue) {
            sheetDue = true;
            handler.post(makeSheet);
        }
    }

    @Override
    public void onShown() {
        show();
    }

    // Draws every sprite into a sheet, in rows, and gives it to the game.
    private void sheet() {
        sheetDue = false;
        if (getWidth() == 0 || getHeight() == 0 || !isAttachedToWindow()) {
            return;
        }
        int[] boxLeft = new int[SPRITES];
        int[] boxTop = new int[SPRITES];
        long area = 0;
        int widest = 0;
        for (int i = 0; i < SPRITES; i++) {
            if (i < OnScreenPad.SPRITES) {
                pad.spriteBox(i, box);
            } else {
                box[2] = dp(HANDLE_WIDTH);
                box[3] = dp(HANDLE_HEIGHT);
            }
            boxLeft[i] = box[0];
            boxTop[i] = box[1];
            sheetWidth[i] = box[2];
            sheetHeight[i] = box[3];
            area += (long) box[2] * box[3];
            widest = Math.max(widest, box[2]);
        }
        int width = 256;
        while (width < widest || (long) width * width < area) {
            width *= 2;
        }
        int x = 0;
        int y = 0;
        int row = 0;
        for (int i = 0; i < SPRITES; i++) {
            if (x + sheetWidth[i] > width) {
                x = 0;
                y += row;
                row = 0;
            }
            sheetX[i] = x;
            sheetY[i] = y;
            x += sheetWidth[i];
            row = Math.max(row, sheetHeight[i]);
        }
        int height = y + row;
        Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(bitmap);
        for (int i = 0; i < SPRITES; i++) {
            canvas.save();
            canvas.clipRect(sheetX[i], sheetY[i], sheetX[i] + sheetWidth[i],
                sheetY[i] + sheetHeight[i]);
            if (i < OnScreenPad.SPRITES) {
                canvas.translate(sheetX[i] - boxLeft[i], sheetY[i] - boxTop[i]);
                pad.drawSprite(canvas, i);
            } else {
                canvas.translate(sheetX[i], sheetY[i]);
                handle.paint(canvas, sheetWidth[i], false);
            }
            canvas.restore();
        }
        int[] pixels = new int[width * height];
        bitmap.getPixels(pixels, 0, width, 0, 0, width, height);
        bitmap.recycle();
        nativeSheet(pixels, width, height);
        sheetMade = true;
        show();
    }

    // Tells the game what to draw, as opaque as the hiding makes it: the pad's sprites that show,
    // none while the editor shows a pad of its own, and the triangle while the drawer is closed.
    // A sheet that is due tells it once it is made: its sprites are other ones.
    private void show() {
        if (sheetDue || !sheetMade) {
            return;
        }
        int count = 0;
        if (editor == null) {
            int pads = pad.showing(padShows);
            for (int i = 0; i < pads; i++) {
                count = put(count, padShows[i * 3], padShows[i * 3 + 1], padShows[i * 3 + 2]);
            }
        }
        if (editor == null && top.getVisibility() == VISIBLE && drawer.getVisibility() != VISIBLE) {
            // Where the closed drawer leaves the triangle's view: at the top edge's middle.
            count = put(count, OnScreenPad.SPRITES, (getWidth() - dp(HANDLE_WIDTH)) / 2, 0);
        }
        nativeShow(shows, count, fade, getWidth(), getHeight());
    }

    // Adds a sprite at x, y of this layer to those that show.
    private int put(int count, int sprite, int x, int y) {
        int at = count * 6;
        shows[at] = sheetX[sprite];
        shows[at + 1] = sheetY[sprite];
        shows[at + 2] = sheetWidth[sprite];
        shows[at + 3] = sheetHeight[sprite];
        shows[at + 4] = x;
        shows[at + 5] = y;
        return count + 1;
    }

    // ---- The settings' panel ----

    // The launcher's look for the panel's and the editor's sliders and switch: the game's
    // window has the bare one SDL gives it.
    private Context themed() {
        Context context = getContext();
        return new ContextThemeWrapper(context, context.getResources().getIdentifier("Launcher",
            "style", context.getPackageName()));
    }

    private void openPanel() {
        final Context context = themed();
        setDrawer(false);
        top.setVisibility(GONE);
        show();
        pad.release();
        // Clear, so that the controls behind it show as they will over the game, and it ends the
        // touches that miss the card.
        FrameLayout shield = new FrameLayout(context);
        shield.setClickable(true);
        LinearLayout card = new LinearLayout(context);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(OnScreenEditor.rounded(OnScreenEditor.CARD, OnScreenEditor.LINE,
            dp(1), dp(16)));
        card.setPadding(dp(20), dp(14), dp(20), dp(16));

        LinearLayout head = row(context);
        TextView title = OnScreenEditor.label(context, "On Screen Controls", 18,
            OnScreenEditor.TEXT);
        title.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        head.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT,
            1));
        Button done = OnScreenEditor.button(context, "Done");
        done.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                closePanel();
                resume();
            }
        });
        head.addView(done, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
            dp(40)));
        card.addView(head);

        LinearLayout power = row(context);
        power.setMinimumHeight(dp(48));
        power.addView(OnScreenEditor.label(context, "On Screen Controls", 16,
            OnScreenEditor.TEXT), new LinearLayout.LayoutParams(0,
            ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        final Switch toggle = new Switch(context);
        toggle.setChecked(on);
        toggle.setThumbTintList(checked(Color.WHITE, 0xFF8C8C8C));
        toggle.setTrackTintList(checked(0x99FFFFFF, 0x40FFFFFF));
        toggle.setFocusable(false);
        toggle.setClickable(false);
        power.addView(toggle);
        power.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                on = !on;
                toggle.setChecked(on);
            }
        });
        card.addView(power);

        addSlider(card, "Button Size", SIZE_LOW, SIZE_HIGH, size, "%", null, new Setter() {
            @Override
            public void set(int value) {
                size = value;
                pad.setSize(value);
            }
        });
        addSlider(card, "Opacity", OPACITY_LOW, 100, opacity, "%", null, new Setter() {
            @Override
            public void set(int value) {
                opacity = value;
                handle.setOpacity(value / 100f);
                pad.setOpacity(value / 100f);
            }
        });
        addSlider(card, "Hide After", 0, HIDE_HIGH, hideAfter, " s", "Never", new Setter() {
            @Override
            public void set(int value) {
                hideAfter = value;
            }
        });

        LinearLayout buttons = row(context);
        buttons.setPadding(0, dp(10), 0, 0);
        Button edit = OnScreenEditor.button(context, "Edit Layout");
        edit.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                closePanel();
                openEditor();
            }
        });
        Button reset = OnScreenEditor.button(context, "Reset Layout");
        reset.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                layout = "";
                pad.setLayout(layout);
            }
        });
        for (Button each : new Button[] {edit, reset}) {
            LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, dp(40), 1);
            params.setMargins(dp(3), 0, dp(3), 0);
            buttons.addView(each, params);
        }
        card.addView(buttons);

        ScrollView scroll = new ScrollView(context);
        scroll.addView(card);
        LayoutParams scrollParams = new LayoutParams(dp(400),
            ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER);
        scrollParams.setMargins(0, dp(8), 0, dp(8));
        shield.addView(scroll, scrollParams);
        addView(shield, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT));
        panel = shield;
        handler.removeCallbacks(hide);
    }

    // Closes the panel and saves what it changed.
    private void closePanel() {
        removeView(panel);
        panel = null;
        save();
    }

    private void openEditor() {
        pad.setVisibility(INVISIBLE);
        editor = new OnScreenEditor(themed(), 0x99000000, layout, size,
            new OnScreenEditor.Done() {
                @Override
                public void onDone(String made) {
                    removeView(editor);
                    editor = null;
                    if (made != null) {
                        layout = made;
                        pad.setLayout(made);
                        save();
                    }
                    pad.setVisibility(VISIBLE);
                    resume();
                }
            });
        addView(editor, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT));
        show();
    }

    // Back to the game: with the controls, or without this layer once they are off.
    private void resume() {
        if (on) {
            top.setVisibility(VISIBLE);
            show();
            schedule();
            return;
        }
        pad.release();
        handler.removeCallbacks(hide);
        ((ViewGroup) getParent()).removeView(this);
        Toast.makeText(getContext(), "On Screen Controls are off. The launcher's settings turn "
            + "them on again.", Toast.LENGTH_LONG).show();
    }

    private void save() {
        if (!nativeChange(on, size, opacity, hideAfter, layout.getBytes(StandardCharsets.UTF_8))) {
            Toast.makeText(getContext(), "The settings could not be saved.", Toast.LENGTH_LONG)
                .show();
        }
    }

    private int dp(float value) {
        return OnScreenEditor.dp(getContext(), value);
    }

    private static LinearLayout row(Context context) {
        LinearLayout row = new LinearLayout(context);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        return row;
    }

    private static ColorStateList checked(int checked, int unchecked) {
        return new ColorStateList(new int[][] {{android.R.attr.state_checked}, {}},
            new int[] {checked, unchecked});
    }

    // A slider of low to high under its name and its value, which shows zero's text at 0 when
    // zero is not null. It sets each value it moves to.
    private void addSlider(LinearLayout card, String name, final int low, int high, int now,
        final String unit, final String zero, final Setter setter) {
        Context context = card.getContext();
        LinearLayout names = row(context);
        names.setPadding(0, dp(8), 0, 0);
        names.addView(OnScreenEditor.label(context, name, 16, OnScreenEditor.TEXT),
            new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        final TextView value = OnScreenEditor.label(context, "", 16, OnScreenEditor.TEXT_DIM);
        names.addView(value);
        card.addView(names);
        final SeekBar bar = OnScreenEditor.slider(context, high - low);
        bar.setProgress(now - low);
        final Runnable shown = new Runnable() {
            @Override
            public void run() {
                int at = bar.getProgress() + low;
                value.setText(at == 0 && zero != null ? zero : at + unit);
            }
        };
        shown.run();
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seek, int progress, boolean user) {
                shown.run();
                if (user) {
                    setter.set(progress + low);
                }
            }

            @Override
            public void onStartTrackingTouch(SeekBar seek) {}

            @Override
            public void onStopTrackingTouch(SeekBar seek) {}
        });
        card.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    // The triangle at the top edge: it points down at the drawer it opens, and up while the
    // drawer is open above it. The view draws the open one; the closed one is the game's to draw,
    // from the sprite paint makes.
    private static final class Handle extends View {
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint edge = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path path = new Path();
        private boolean open;
        private float opacity = 1f;

        Handle(Context context) {
            super(context);
            edge.setStyle(Paint.Style.STROKE);
            edge.setStrokeJoin(Paint.Join.ROUND);
            edge.setStrokeWidth(OnScreenEditor.dp(context, 1.5f));
            setFocusable(false);
        }

        void setOpen(boolean to) {
            if (open != to) {
                open = to;
                invalidate();
            }
        }

        // How opaque the triangle is, 0 to 1.
        void setOpacity(float to) {
            opacity = to;
            if (open) {
                invalidate();
            }
        }

        @Override
        protected void onDraw(Canvas canvas) {
            if (open) {
                paint(canvas, getWidth(), true);
            }
        }

        // Draws the triangle in a box as wide as width, at its top.
        void paint(Canvas canvas, float width, boolean open) {
            fill.setColor(Color.argb(Math.round(opacity * 255f), 255, 255, 255));
            edge.setColor(Color.argb(Math.round(opacity * 128f), 0, 0, 0));
            float middle = width / 2f;
            float half = OnScreenEditor.dp(getContext(), 15);
            float near = OnScreenEditor.dp(getContext(), 4);
            float far = OnScreenEditor.dp(getContext(), 18);
            path.rewind();
            path.moveTo(middle - half, open ? far : near);
            path.lineTo(middle + half, open ? far : near);
            path.lineTo(middle, open ? near : far);
            path.close();
            canvas.drawPath(path, fill);
            canvas.drawPath(path, edge);
        }
    }
}
