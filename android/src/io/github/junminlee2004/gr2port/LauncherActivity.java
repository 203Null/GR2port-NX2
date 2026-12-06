// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.junminlee2004.gr2port;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.graphics.drawable.StateListDrawable;
import android.content.res.ColorStateList;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.text.Editable;
import android.text.Html;
import android.text.InputType;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.TextWatcher;
import android.text.style.BulletSpan;
import android.text.style.StyleSpan;
import android.text.util.Linkify;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;
import java.io.File;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

// The app's first screen: the game's art with Play and Settings, and the settings in pages, as the
// desktop launcher's Setup dialog. The settings come from libmain.so (settings_bridge.cpp), which
// this loads before the game's activity starts in the same process; they are saved when the
// settings close, at Play and when the app leaves the screen.
public class LauncherActivity extends Activity {
    private static final String TAG = "GR2port";

    private static native byte[] nativePages();
    private static native byte[] nativeChange(int page, int row, byte[] value);
    private static native byte[] nativeDefaults();
    private static native boolean nativeSave();
    private static native byte[] nativeBuild();

    // White on black.
    private static final int BACKGROUND = Color.BLACK;
    private static final int TEXT = Color.WHITE;
    private static final int TEXT_DIM = 0xB3FFFFFF;
    private static final int LINE = 0x40FFFFFF;
    private static final int RIPPLE = 0x33FFFFFF;
    private static final int PICK_FOLDER = 1;

    private boolean loaded;
    private FrameLayout home;
    private Button homeSettings;
    private View settings;
    // The on screen controls' layout editor, while it shows in place of the settings.
    private View editor;
    private JSONArray pages;
    private int page;
    private LinearLayout rail;
    private TextView pageTitle;
    private ScrollView scroll;
    private LinearLayout rows;
    private Button defaults;
    // Restyles the list when the screen goes between touch and a pad.
    private final ViewTreeObserver.OnTouchModeChangeListener touchMode =
        new ViewTreeObserver.OnTouchModeChangeListener() {
            @Override
            public void onTouchModeChanged(boolean touch) {
                if (settings != null) {
                    styleRail();
                }
            }
        };
    // The view of each row that takes a pad's focus: the row itself, or its slider, button or
    // text field; null for headings and notes.
    private final ArrayList<View> targets = new ArrayList<>();
    // The row a picked folder goes to, while the folder picker or All files access is open.
    private int folderRow = -1;
    private boolean askedAccess;
    // The release the updater found, until the launcher has offered it, and whether its
    // download waits for the launcher to be on the screen again.
    private Updater.Release update;
    private boolean updateDownloaded;
    private boolean resumed;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        GR2portActivity.nameFolders(this);
        try {
            System.loadLibrary("main");
            loaded = true;
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "libmain.so could not be loaded", e);
        }
        getWindow().getAttributes().layoutInDisplayCutoutMode =
            WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setDecorFitsSystemWindows(false);
        home = buildHome();
        setContentView(home);
        hideSystemBars();
        if (loaded) {
            checkForUpdate();
        }
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused) {
            hideSystemBars();
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        resumed = false;
        save();
    }

    // Back in the app: the settings shown again as they now are, since files may have moved
    // meanwhile; and back from Android's All files access page, on to the folder picker once it
    // is on.
    @Override
    protected void onResume() {
        super.onResume();
        if (settings != null) {
            JSONArray fresh = parse(nativePages());
            if (fresh != null) {
                pages = fresh;
                fillRows(focusedRow());
            }
        }
        if (askedAccess) {
            askedAccess = false;
            if (Environment.isExternalStorageManager()) {
                pickFolder();
            } else {
                folderRow = -1;
                Toast.makeText(this, "Without All files access the game is read from the app's "
                    + "own folder.", Toast.LENGTH_LONG).show();
            }
        }
        resumed = true;
        askUpdate();
        if (updateDownloaded) {
            updateDownloaded = false;
            Updater.install(this);
        }
    }

    // The updater's answer comes on a thread of its own.
    private void checkForUpdate() {
        final String build = new String(nativeBuild(), StandardCharsets.UTF_8);
        new Thread(new Runnable() {
            @Override
            public void run() {
                final Updater.Release release = Updater.check(LauncherActivity.this, build);
                if (release == null) {
                    return;
                }
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        update = release;
                        askUpdate();
                    }
                });
            }
        }, "GR2port:Updater").start();
    }

    // Shows the name and notes of the release the updater found, as the desktop launcher does,
    // and installs the release when the player wants it. The offer waits for the launcher's
    // first screen, as the desktop launcher's waits for its dialogs to close.
    private void askUpdate() {
        if (update == null || !resumed || settings != null) {
            return;
        }
        final Updater.Release release = update;
        update = null;
        SpannableStringBuilder message = new SpannableStringBuilder(release.name);
        message.setSpan(new StyleSpan(Typeface.BOLD), 0, message.length(),
            Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        // The notes end in the empty lines of their last paragraph.
        Spanned notes = Html.fromHtml(release.notes, Html.FROM_HTML_MODE_COMPACT);
        int end = notes.length();
        while (end > 0 && Character.isWhitespace(notes.charAt(end - 1))) {
            end--;
        }
        message.append("\n\n").append(notes, 0, end).append("\n\nDo you want to update now?");
        // Html draws the point of a list's line a few pixels wide and against its text.
        for (BulletSpan point : message.getSpans(0, message.length(), BulletSpan.class)) {
            message.setSpan(new BulletSpan(dp(8), TEXT, dp(2)), message.getSpanStart(point),
                message.getSpanEnd(point), message.getSpanFlags(point));
            message.removeSpan(point);
        }
        show(new AlertDialog.Builder(this)
            .setTitle("Update Available")
            .setMessage(message)
            .setPositiveButton("Update", new DialogInterface.OnClickListener() {
                @Override
                public void onClick(DialogInterface dialog, int which) {
                    installUpdate(release);
                }
            })
            .setNegativeButton("Not Now", null)
            .create());
    }

    // Downloads a release behind a progress window and opens it in Android's installer.
    private void installUpdate(final Updater.Release release) {
        final Updater.Download download = new Updater.Download();
        final ProgressBar bar =
            new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setIndeterminate(true);
        bar.setProgressTintList(ColorStateList.valueOf(Color.WHITE));
        bar.setProgressBackgroundTintList(ColorStateList.valueOf(0x4DFFFFFF));
        bar.setIndeterminateTintList(ColorStateList.valueOf(Color.WHITE));
        FrameLayout holder = new FrameLayout(this);
        holder.setPadding(dp(24), dp(8), dp(24), 0);
        holder.addView(bar, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));
        final AlertDialog progress = new AlertDialog.Builder(this)
            .setTitle("Update Available")
            .setMessage("Downloading the update...")
            .setView(holder)
            .setNegativeButton("Cancel", new DialogInterface.OnClickListener() {
                @Override
                public void onClick(DialogInterface dialog, int which) {
                    download.stopped = true;
                }
            })
            .setCancelable(false)
            .create();
        show(progress);
        // The bar follows the download while its window shows. It counts in KB, which fit its
        // numbers.
        final Handler handler = new Handler(Looper.getMainLooper());
        handler.post(new Runnable() {
            @Override
            public void run() {
                if (!progress.isShowing()) {
                    return;
                }
                final long size = download.size;
                bar.setIndeterminate(size <= 0);
                if (size > 0) {
                    bar.setMax((int) (size / 1024));
                    bar.setProgress((int) (download.received / 1024));
                }
                handler.postDelayed(this, 100);
            }
        });
        new Thread(new Runnable() {
            @Override
            public void run() {
                final boolean whole = Updater.download(LauncherActivity.this, release, download);
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        progress.dismiss();
                        if (!whole) {
                            if (!download.stopped) {
                                updateFailed();
                            }
                        } else if (resumed) {
                            Updater.install(LauncherActivity.this);
                        } else {
                            updateDownloaded = true;
                        }
                    }
                });
            }
        }, "GR2port:Updater").start();
    }

    private void updateFailed() {
        show(new AlertDialog.Builder(this)
            .setTitle("Update Available")
            .setMessage("The update could not be installed.")
            .setPositiveButton("OK", null)
            .create());
    }

    // Choose Folder: the game reads its folder by path, which outside the app's own folder takes
    // All files access. Android's page for it opens first when it is off.
    private void chooseFolder(int row) {
        folderRow = row;
        if (Environment.isExternalStorageManager()) {
            pickFolder();
            return;
        }
        show(new AlertDialog.Builder(this)
            .setTitle("All Files Access")
            .setMessage("To read the game from a folder of your choice, Gravity Rush 2 needs All "
                + "files access. Turn it on in the page that opens, then come back.")
            .setPositiveButton("Open", new DialogInterface.OnClickListener() {
                @Override
                public void onClick(DialogInterface dialog, int which) {
                    askedAccess = true;
                    startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + getPackageName())));
                }
            })
            .setNegativeButton("Cancel", new DialogInterface.OnClickListener() {
                @Override
                public void onClick(DialogInterface dialog, int which) {
                    folderRow = -1;
                }
            })
            .create());
    }

    private void pickFolder() {
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_FOLDER);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_FOLDER) {
            return;
        }
        int row = folderRow;
        folderRow = -1;
        if (result != RESULT_OK || data == null || data.getData() == null || row < 0) {
            return;
        }
        String path = folderPath(data.getData());
        if (path == null) {
            Toast.makeText(this, "Choose a folder on the phone's storage or an SD card.",
                Toast.LENGTH_LONG).show();
            return;
        }
        change(row, path, true);
    }

    // The path of a folder the picker gave, on the phone's storage or an SD card; null for any
    // other place, such as a cloud drive.
    private String folderPath(Uri tree) {
        if (!"com.android.externalstorage.documents".equals(tree.getAuthority())) {
            return null;
        }
        String id = DocumentsContract.getTreeDocumentId(tree);
        int colon = id.indexOf(':');
        if (colon < 0) {
            return null;
        }
        String volume = id.substring(0, colon);
        String inside = id.substring(colon + 1);
        StorageManager storage = getSystemService(StorageManager.class);
        for (StorageVolume candidate : storage.getStorageVolumes()) {
            boolean match = "primary".equals(volume) ? candidate.isPrimary()
                                                     : volume.equals(candidate.getUuid());
            File root = candidate.getDirectory();
            if (match && root != null) {
                return inside.isEmpty() ? root.getPath() : new File(root, inside).getPath();
            }
        }
        return null;
    }

    private void hideSystemBars() {
        WindowInsetsController controller = getWindow().getInsetsController();
        if (controller != null) {
            controller.hide(WindowInsets.Type.systemBars());
            controller.setSystemBarsBehavior(
                WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
    }

    // A pad's A confirms and B goes back, as on the desktop launcher; L1 and R1 turn the pages.
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        switch (event.getKeyCode()) {
        case KeyEvent.KEYCODE_BUTTON_A:
            return super.dispatchKeyEvent(new KeyEvent(event.getDownTime(), event.getEventTime(),
                event.getAction(), KeyEvent.KEYCODE_DPAD_CENTER, event.getRepeatCount()));
        case KeyEvent.KEYCODE_BUTTON_B:
            return super.dispatchKeyEvent(new KeyEvent(event.getDownTime(), event.getEventTime(),
                event.getAction(), KeyEvent.KEYCODE_BACK, event.getRepeatCount()));
        case KeyEvent.KEYCODE_BUTTON_L1:
        case KeyEvent.KEYCODE_BUTTON_R1:
            if (settings != null && editor == null && pages != null
                    && event.getAction() == KeyEvent.ACTION_DOWN) {
                int step = event.getKeyCode() == KeyEvent.KEYCODE_BUTTON_R1 ? 1 : -1;
                showPage((page + step + pages.length()) % pages.length(), true);
            }
            return true;
        default:
            return super.dispatchKeyEvent(event);
        }
    }

    // Back, and a pad's B: from a page's rows to the page in the list, from the list out of the
    // settings.
    @Override
    public void onBackPressed() {
        if (editor != null) {
            closeEditor(-1, null);
            return;
        }
        if (settings != null) {
            View focus = getCurrentFocus();
            if (focus != null && !inRail(focus)) {
                rail.getChildAt(page).requestFocus();
                return;
            }
            closeSettings();
            return;
        }
        super.onBackPressed();
    }

    private boolean inRail(View view) {
        for (View v = view; v != null;
             v = v.getParent() instanceof View ? (View) v.getParent() : null) {
            if (v == rail) {
                return true;
            }
        }
        return false;
    }

    private int dp(float value) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, value,
            getResources().getDisplayMetrics()));
    }

    private Bitmap asset(String name) {
        try (InputStream in = getAssets().open(name)) {
            return BitmapFactory.decodeStream(in);
        } catch (Exception e) {
            Log.e(TAG, "No " + name, e);
            return null;
        }
    }

    private static ColorStateList checkedColors(int checked, int unchecked) {
        return new ColorStateList(new int[][] {{android.R.attr.state_checked}, {}},
            new int[] {checked, unchecked});
    }

    // A rounded fill, with an outline when stroke is not transparent, that ripples when touched.
    private Drawable buttonBackground(int fill, int stroke, float radius) {
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(fill);
        shape.setCornerRadius(radius);
        if (stroke != Color.TRANSPARENT) {
            shape.setStroke(dp(2), stroke);
        }
        GradientDrawable mask = new GradientDrawable();
        mask.setColor(Color.WHITE);
        mask.setCornerRadius(radius);
        return new RippleDrawable(ColorStateList.valueOf(fill == Color.WHITE ? 0x33000000 : RIPPLE),
            shape, mask);
    }

    // Shows a dialog whose list and buttons a pad's A presses too, as in the activity.
    private static void show(final AlertDialog dialog) {
        dialog.setOnKeyListener(new DialogInterface.OnKeyListener() {
            @Override
            public boolean onKey(DialogInterface shown, int key, KeyEvent event) {
                if (key != KeyEvent.KEYCODE_BUTTON_A) {
                    return false;
                }
                return dialog.getWindow().superDispatchKeyEvent(
                    new KeyEvent(event.getDownTime(), event.getEventTime(), event.getAction(),
                        KeyEvent.KEYCODE_DPAD_CENTER, event.getRepeatCount()));
            }
        });
        dialog.show();
    }

    private static GradientDrawable rounded(int fill, int stroke, int width, float radius) {
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(fill);
        shape.setCornerRadius(radius);
        if (stroke != Color.TRANSPARENT) {
            shape.setStroke(width, stroke);
        }
        return shape;
    }

    // A row's look: a white outline while a pad's focus is on it or on its control, and a ripple
    // when touched.
    private Drawable rowBackground() {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[] {android.R.attr.state_focused},
            rounded(0x14FFFFFF, Color.WHITE, dp(2), dp(12)));
        return new RippleDrawable(ColorStateList.valueOf(RIPPLE), states,
            rounded(Color.WHITE, Color.TRANSPARENT, 0, dp(12)));
    }

    // An outlined button, which turns solid white with black text under a pad's focus.
    private void outlined(Button button, float radius) {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[] {android.R.attr.state_focused},
            rounded(Color.WHITE, Color.TRANSPARENT, 0, radius));
        states.addState(new int[] {}, rounded(Color.BLACK, Color.WHITE, dp(2), radius));
        button.setBackground(new RippleDrawable(ColorStateList.valueOf(RIPPLE), states,
            rounded(Color.WHITE, Color.TRANSPARENT, 0, radius)));
        button.setTextColor(new ColorStateList(
            new int[][] {{android.R.attr.state_focused}, {}}, new int[] {Color.BLACK, TEXT}));
        button.setStateListAnimator(null);
    }

    // ---- Home ----

    private FrameLayout buildHome() {
        FrameLayout layout = new FrameLayout(this);
        layout.setBackgroundColor(Color.BLACK);

        ImageView splash = new ImageView(this);
        splash.setScaleType(ImageView.ScaleType.CENTER_CROP);
        splash.setImageBitmap(asset("launcher/splash.jpg"));
        layout.addView(splash, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT));

        // The art darkens toward the buttons on the right and the logo at the bottom.
        View side = new View(this);
        side.setBackground(new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT,
            new int[] {0x00000000, 0x00000000, 0xC0000000}));
        layout.addView(side, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT));
        View bottom = new View(this);
        bottom.setBackground(new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
            new int[] {0x00000000, 0xB0000000}));
        layout.addView(bottom, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            dp(160), Gravity.BOTTOM));

        ImageView logo = new ImageView(this);
        logo.setImageBitmap(asset("launcher/logo.png"));
        logo.setAdjustViewBounds(true);
        FrameLayout.LayoutParams logoParams =
            new FrameLayout.LayoutParams(dp(300), ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.START);
        logoParams.setMargins(dp(32), 0, 0, dp(24));
        layout.addView(logo, logoParams);

        LinearLayout buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.VERTICAL);
        Button play = homeButton("Play", true);
        play.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                play();
            }
        });
        Button options = homeButton("Settings", false);
        homeSettings = options;
        options.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                openSettings();
            }
        });
        options.setEnabled(loaded);
        play.setFocusedByDefault(true);
        buttons.addView(play);
        LinearLayout.LayoutParams gap =
            new LinearLayout.LayoutParams(dp(240), dp(56));
        gap.topMargin = dp(14);
        buttons.addView(options, gap);
        FrameLayout.LayoutParams buttonsParams =
            new FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.END | Gravity.CENTER_VERTICAL);
        buttonsParams.setMargins(0, 0, dp(56), 0);
        layout.addView(buttons, buttonsParams);
        play.requestFocus();
        return layout;
    }

    private Button homeButton(String text, boolean primary) {
        Button button = new Button(this);
        button.setText(text);
        button.setAllCaps(false);
        button.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        button.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        button.setTextColor(primary ? Color.BLACK : TEXT);
        button.setBackground(primary ? buttonBackground(Color.WHITE, Color.TRANSPARENT, dp(28))
                                     : buttonBackground(0xCC000000, Color.WHITE, dp(28)));
        button.setStateListAnimator(null);
        button.setFocusable(true);
        button.setLayoutParams(new LinearLayout.LayoutParams(dp(240), dp(56)));
        // A pad's focus grows the button.
        button.setOnFocusChangeListener(new View.OnFocusChangeListener() {
            @Override
            public void onFocusChange(View v, boolean focused) {
                float scale = focused ? 1.06f : 1f;
                v.animate().scaleX(scale).scaleY(scale).setDuration(120).start();
            }
        });
        return button;
    }

    private void play() {
        save();
        startActivity(new Intent(this, GR2portActivity.class));
        finish();
    }

    // ---- Settings ----

    private void openSettings() {
        pages = parse(nativePages());
        if (pages == null) {
            Toast.makeText(this, "The settings could not be read.", Toast.LENGTH_LONG).show();
            return;
        }
        settings = buildSettings();
        setContentView(settings);
        settings.getViewTreeObserver().addOnTouchModeChangeListener(touchMode);
        showPage(0, true);
    }

    private void closeSettings() {
        save();
        settings.getViewTreeObserver().removeOnTouchModeChangeListener(touchMode);
        settings = null;
        setContentView(home);
        homeSettings.requestFocus();
        askUpdate();
    }

    private void save() {
        if (pages != null && !nativeSave()) {
            Toast.makeText(this, "The settings could not be saved.", Toast.LENGTH_LONG).show();
        }
    }

    private static JSONArray parse(byte[] bytes) {
        if (bytes == null) {
            return null;
        }
        try {
            return new JSONArray(new String(bytes, StandardCharsets.UTF_8));
        } catch (JSONException e) {
            Log.e(TAG, "Unreadable settings", e);
            return null;
        }
    }

    private View buildSettings() {
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.HORIZONTAL);
        layout.setBackgroundColor(BACKGROUND);

        // The pages down the left, under a way back.
        LinearLayout side = new LinearLayout(this);
        side.setOrientation(LinearLayout.VERTICAL);
        side.setBackgroundColor(BACKGROUND);
        side.setPadding(dp(12), dp(12), dp(12), dp(12));
        TextView back = new TextView(this);
        back.setText("\u2190  Settings");
        back.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
        back.setTextColor(TEXT);
        back.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        back.setGravity(Gravity.CENTER_VERTICAL);
        back.setPadding(dp(12), 0, dp(12), 0);
        back.setBackground(rowBackground());
        back.setFocusable(true);
        back.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                closeSettings();
            }
        });
        side.addView(back, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            dp(56)));
        rail = new LinearLayout(this);
        rail.setOrientation(LinearLayout.VERTICAL);
        for (int i = 0; i < pages.length(); i++) {
            final int index = i;
            TextView entry = new TextView(this);
            entry.setText(pages.optJSONObject(i).optString("title"));
            entry.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
            entry.setGravity(Gravity.CENTER_VERTICAL);
            entry.setPadding(dp(16), 0, dp(16), 0);
            entry.setFocusable(true);
            entry.setId(View.generateViewId());
            // A pad's focus shows the page it lands on.
            entry.setOnFocusChangeListener(new View.OnFocusChangeListener() {
                @Override
                public void onFocusChange(View v, boolean focused) {
                    if (focused && index != page) {
                        showPage(index, false);
                    } else {
                        styleRail();
                    }
                }
            });
            entry.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    showPage(index, false);
                    // A pad's A enters the page.
                    if (!v.isInTouchMode()) {
                        focusFirstRow();
                    }
                }
            });
            LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(48));
            params.topMargin = dp(4);
            rail.addView(entry, params);
        }
        ScrollView railScroll = new ScrollView(this);
        railScroll.addView(rail);
        side.addView(railScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        layout.addView(side, new LinearLayout.LayoutParams(dp(220),
            ViewGroup.LayoutParams.MATCH_PARENT));
        View divider = new View(this);
        divider.setBackgroundColor(LINE);
        layout.addView(divider, new LinearLayout.LayoutParams(dp(1),
            ViewGroup.LayoutParams.MATCH_PARENT));

        // The page: its title and Restore Defaults over its rows.
        LinearLayout main = new LinearLayout(this);
        main.setOrientation(LinearLayout.VERTICAL);
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(24), dp(12), dp(16), dp(4));
        pageTitle = new TextView(this);
        pageTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 24);
        pageTitle.setTextColor(TEXT);
        bar.addView(pageTitle, new LinearLayout.LayoutParams(0,
            ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        defaults = new Button(this);
        defaults.setText("Restore Defaults");
        defaults.setAllCaps(false);
        outlined(defaults, dp(22));
        defaults.setPadding(dp(20), 0, dp(20), 0);
        defaults.setId(View.generateViewId());
        defaults.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                askDefaults();
            }
        });
        bar.addView(defaults, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
            dp(44)));
        main.addView(bar);
        scroll = new ScrollView(this);
        rows = new LinearLayout(this);
        rows.setOrientation(LinearLayout.VERTICAL);
        rows.setPadding(0, 0, 0, dp(24));
        scroll.addView(rows);
        main.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            0, 1));
        layout.addView(main, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT,
            1));
        return layout;
    }

    private void askDefaults() {
        show(new AlertDialog.Builder(this)
            .setTitle("Restore Defaults")
            .setMessage("Every setting but the online account goes back to its default.")
            .setPositiveButton("Restore", new DialogInterface.OnClickListener() {
                @Override
                public void onClick(DialogInterface dialog, int which) {
                    JSONArray changed = parse(nativeDefaults());
                    if (changed != null) {
                        pages = changed;
                        showPage(page, false);
                    }
                }
            })
            .setNegativeButton("Cancel", null)
            .create());
    }

    // The list's look: the page shown is a solid white pill while a pad's focus is on it or the
    // screen takes touch, and an outlined one while a pad's focus is in its rows.
    private void styleRail() {
        for (int i = 0; i < rail.getChildCount(); i++) {
            TextView entry = (TextView) rail.getChildAt(i);
            boolean selected = i == page;
            boolean solid = selected && (entry.isFocused() || entry.isInTouchMode());
            // A pad's first press after touch lands on the page shown.
            entry.setFocusedByDefault(selected);
            entry.setTextColor(solid ? Color.BLACK : TEXT);
            entry.setTypeface(Typeface.create(selected ? "sans-serif-medium" : "sans-serif",
                Typeface.NORMAL));
            GradientDrawable pill = rounded(solid ? Color.WHITE : Color.TRANSPARENT,
                selected && !solid ? Color.WHITE : Color.TRANSPARENT, dp(2), dp(24));
            entry.setBackground(new RippleDrawable(ColorStateList.valueOf(RIPPLE), pill,
                rounded(Color.WHITE, Color.TRANSPARENT, 0, dp(24))));
        }
    }

    // Edit Layout: the on screen controls' layout editor in place of the settings, on the layout
    // the row holds. The layout it makes is the row's new value.
    private void editLayout(final int row, JSONObject shown) {
        editor = new OnScreenEditor(this, BACKGROUND, shown.optString("layout"),
            shown.optInt("size", 100), new OnScreenEditor.Done() {
                @Override
                public void onDone(String layout) {
                    closeEditor(row, layout);
                }
            });
        setContentView(editor);
    }

    // Back to the settings, with the layout the editor made when it is not null.
    private void closeEditor(int row, String layout) {
        editor = null;
        setContentView(settings);
        if (layout != null) {
            change(row, layout, true);
        }
    }

    private void focusFirstRow() {
        for (View target : targets) {
            if (target != null) {
                target.requestFocus();
                return;
            }
        }
    }

    private void showPage(int index, boolean focusRail) {
        page = index;
        styleRail();
        JSONObject shown = pages.optJSONObject(index);
        pageTitle.setText(shown.optString("title"));
        fillRows(-1);
        scroll.scrollTo(0, 0);
        if (focusRail) {
            rail.getChildAt(index).requestFocus();
        }
    }

    // Shows the page's rows again from pages, keeping the scroll and the focus at row focused.
    private void fillRows(int focused) {
        final int y = scroll.getScrollY();
        rows.removeAllViews();
        targets.clear();
        JSONArray list = pages.optJSONObject(page).optJSONArray("rows");
        for (int i = 0; i < list.length(); i++) {
            rows.addView(rowView(i, list.optJSONObject(i)));
        }
        // Left from a row goes to its page in the list, and Right from the list and Down from
        // Restore Defaults to the page's first row.
        View first = null;
        for (View target : targets) {
            if (target == null) {
                continue;
            }
            target.setId(View.generateViewId());
            target.setNextFocusLeftId(rail.getChildAt(page).getId());
            if (target.getParent() != rows) {
                target.setOnFocusChangeListener(new View.OnFocusChangeListener() {
                    @Override
                    public void onFocusChange(View v, boolean focused) {
                        final View row = (View) v.getParent();
                        if (focused) {
                            row.post(new Runnable() {
                                @Override
                                public void run() {
                                    row.requestRectangleOnScreen(
                                        new Rect(0, 0, row.getWidth(), row.getHeight()), false);
                                }
                            });
                        }
                    }
                });
            }
            if (first == null) {
                first = target;
                target.setNextFocusUpId(defaults.getId());
            }
        }
        int firstId = first != null ? first.getId() : View.NO_ID;
        for (int i = 0; i < rail.getChildCount(); i++) {
            rail.getChildAt(i).setNextFocusRightId(firstId);
        }
        defaults.setNextFocusDownId(firstId);
        defaults.setNextFocusLeftId(rail.getChildAt(page).getId());
        scroll.post(new Runnable() {
            @Override
            public void run() {
                scroll.scrollTo(0, y);
            }
        });
        if (focused >= 0 && focused < targets.size() && targets.get(focused) != null) {
            targets.get(focused).requestFocus();
        }
    }

    private int focusedRow() {
        View focus = getCurrentFocus();
        while (focus != null && focus.getParent() != rows) {
            focus = focus.getParent() instanceof View ? (View) focus.getParent() : null;
        }
        return focus == null ? -1 : rows.indexOfChild(focus);
    }

    // Sends a row's new value; refresh shows the page again, for the rows it changes too. The page
    // also shows again when the change moved another of its rows, as a trigger's minimum pushes
    // its maximum.
    private void change(int row, String value, boolean refresh) {
        int focused = focusedRow();
        JSONArray changed = parse(nativeChange(page, row, value.getBytes(StandardCharsets.UTF_8)));
        if (changed == null) {
            Toast.makeText(this, "The setting could not be changed.", Toast.LENGTH_SHORT).show();
            return;
        }
        JSONArray before = pages.optJSONObject(page).optJSONArray("rows");
        pages = changed;
        if (refresh || othersChanged(before, row)) {
            fillRows(focused);
        }
    }

    // Whether the page's rows but row differ from before.
    private boolean othersChanged(JSONArray before, int row) {
        JSONArray after = pages.optJSONObject(page).optJSONArray("rows");
        if (before == null || after == null || before.length() != after.length()) {
            return true;
        }
        for (int i = 0; i < after.length(); i++) {
            if (i != row && !String.valueOf(before.opt(i)).equals(String.valueOf(after.opt(i)))) {
                return true;
            }
        }
        return false;
    }

    private TextView text(String value, int sp, int color) {
        TextView view = new TextView(this);
        view.setText(value);
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        view.setTextColor(color);
        return view;
    }

    // A row's frame, 12 dp in from the page's sides, with its text where the headings' is. Its
    // outline shows while it or the control target in it has a pad's focus.
    private LinearLayout rowFrame(int orientation, View target) {
        LinearLayout frame = new LinearLayout(this);
        frame.setOrientation(orientation);
        frame.setGravity(Gravity.CENTER_VERTICAL);
        frame.setMinimumHeight(dp(64));
        frame.setPadding(dp(12), dp(10), dp(12), dp(10));
        frame.setBackground(rowBackground());
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.setMargins(dp(12), dp(2), dp(12), dp(2));
        frame.setLayoutParams(params);
        if (target == null) {
            frame.setFocusable(true);
            targets.add(frame);
        } else {
            frame.setAddStatesFromChildren(true);
            targets.add(target);
        }
        return frame;
    }

    // The choices a player picks from, with the current one marked.
    private void pick(final int index, String label, JSONArray choices, final int choice,
        int picks) {
        String[] names = new String[Math.min(picks, choices.length())];
        for (int i = 0; i < names.length; i++) {
            names[i] = choices.optString(i);
        }
        show(new AlertDialog.Builder(this)
            .setTitle(label)
            .setSingleChoiceItems(names, choice < names.length ? choice : -1,
                new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        dialog.dismiss();
                        if (which != choice) {
                            change(index, Integer.toString(which), true);
                        }
                    }
                })
            .setNegativeButton("Cancel", null)
            .create());
    }

    private View rowView(final int index, JSONObject row) {
        String kind = row.optString("kind");
        final String label = row.optString("label");
        switch (kind) {
        case "heading": {
            TextView heading = text(label.toUpperCase(), 13, TEXT);
            heading.setLetterSpacing(0.08f);
            heading.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            heading.setPadding(dp(24), dp(20), dp(24), dp(4));
            targets.add(null);
            return heading;
        }
        case "note": {
            TextView note = text(label, 14, TEXT_DIM);
            note.setPadding(dp(24), dp(8), dp(24), dp(8));
            note.setAutoLinkMask(Linkify.WEB_URLS);
            note.setLinkTextColor(TEXT);
            note.setTextIsSelectable(false);
            targets.add(null);
            return note;
        }
        case "switch": {
            LinearLayout frame = rowFrame(LinearLayout.HORIZONTAL, null);
            frame.addView(text(label, 16, TEXT), new LinearLayout.LayoutParams(0,
                ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            final Switch toggle = new Switch(this);
            toggle.setChecked(row.optBoolean("on"));
            toggle.setThumbTintList(checkedColors(Color.WHITE, 0xFF8C8C8C));
            toggle.setTrackTintList(checkedColors(0x99FFFFFF, 0x40FFFFFF));
            toggle.setFocusable(false);
            toggle.setClickable(false);
            frame.addView(toggle);
            frame.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    toggle.setChecked(!toggle.isChecked());
                    change(index, toggle.isChecked() ? "1" : "0", true);
                }
            });
            return frame;
        }
        case "choice": {
            LinearLayout frame = rowFrame(LinearLayout.VERTICAL, null);
            frame.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
            final JSONArray choices = row.optJSONArray("choices");
            final int choice = row.optInt("choice");
            final int picks = row.optInt("picks", choices.length());
            frame.addView(text(label, 16, TEXT));
            TextView value = text(choices.optString(choice, ""), 14, TEXT_DIM);
            value.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            frame.addView(value);
            frame.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    pick(index, label, choices, choice, picks);
                }
            });
            return frame;
        }
        case "binding": {
            LinearLayout frame = rowFrame(LinearLayout.VERTICAL, null);
            frame.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
            frame.addView(text(label, 16, TEXT));
            TextView value = text(PadCapture.text(row), 14, TEXT_DIM);
            value.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            frame.addView(value);
            final boolean together = row.optBoolean("together");
            frame.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    new PadCapture(LauncherActivity.this, label, together,
                        new PadCapture.Done() {
                            @Override
                            public void onDone(String inputs) {
                                change(index, inputs, true);
                            }
                        }).show();
                }
            });
            return frame;
        }
        case "slider": {
            final SeekBar bar = new SeekBar(this);
            LinearLayout frame = rowFrame(LinearLayout.VERTICAL, bar);
            final int low = row.optInt("low");
            final int high = row.optInt("high");
            final String unit = row.optString("unit");
            final int fallback = row.optInt("fallback");
            // What the row shows at 0 in place of the number, when it names it.
            final String zero = row.optString("zero");
            LinearLayout top = new LinearLayout(this);
            top.setOrientation(LinearLayout.HORIZONTAL);
            top.addView(text(label, 16, TEXT), new LinearLayout.LayoutParams(0,
                ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            final TextView value = text("", 16, TEXT_DIM);
            top.addView(value);
            frame.addView(top, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
            bar.setMax(high - low);
            bar.setProgress(row.optInt("value") - low);
            bar.setPadding(dp(4), dp(8), dp(4), dp(4));
            bar.setFocusable(true);
            bar.setProgressTintList(ColorStateList.valueOf(Color.WHITE));
            bar.setThumbTintList(ColorStateList.valueOf(Color.WHITE));
            bar.setProgressBackgroundTintList(ColorStateList.valueOf(0x4DFFFFFF));
            final Runnable show = new Runnable() {
                @Override
                public void run() {
                    int shown = bar.getProgress() + low;
                    value.setText((shown == 0 && !zero.isEmpty() ? zero : shown + unit)
                        + (shown == fallback ? "  (default)" : ""));
                }
            };
            show.run();
            bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
                private boolean dragging;

                @Override
                public void onProgressChanged(SeekBar seek, int progress, boolean user) {
                    show.run();
                    // A pad's Left and Right change it a step at a time.
                    if (user && !dragging) {
                        change(index, Integer.toString(progress + low), false);
                    }
                }

                @Override
                public void onStartTrackingTouch(SeekBar seek) {
                    dragging = true;
                }

                @Override
                public void onStopTrackingTouch(SeekBar seek) {
                    dragging = false;
                    change(index, Integer.toString(seek.getProgress() + low), false);
                }
            });
            frame.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
            return frame;
        }
        case "button": {
            Button button = new Button(this);
            LinearLayout frame = rowFrame(LinearLayout.HORIZONTAL, button);
            frame.setBackground(null);
            button.setText(label);
            button.setAllCaps(false);
            outlined(button, dp(22));
            button.setPadding(dp(24), 0, dp(24), 0);
            final boolean picks = "folder".equals(row.optString("action"));
            final JSONObject layout = "layout".equals(row.optString("action")) ? row : null;
            button.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    if (picks) {
                        chooseFolder(index);
                    } else if (layout != null) {
                        editLayout(index, layout);
                    } else {
                        change(index, "", true);
                    }
                }
            });
            frame.addView(button, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(44)));
            return frame;
        }
        case "text": {
            EditText field = new EditText(this);
            LinearLayout frame = rowFrame(LinearLayout.VERTICAL, field);
            frame.addView(text(label, 16, TEXT));
            field.setText(row.optString("text"));
            field.setTextColor(TEXT);
            field.setSingleLine(true);
            field.setInputType(row.optBoolean("secret")
                    ? InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD
                    : InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
            field.setBackgroundTintList(ColorStateList.valueOf(Color.WHITE));
            field.addTextChangedListener(new TextWatcher() {
                @Override
                public void beforeTextChanged(CharSequence s, int start, int count, int after) {}

                @Override
                public void onTextChanged(CharSequence s, int start, int before, int count) {}

                @Override
                public void afterTextChanged(Editable s) {
                    change(index, s.toString(), false);
                }
            });
            frame.addView(field, new LinearLayout.LayoutParams(dp(360),
                ViewGroup.LayoutParams.WRAP_CONTENT));
            return frame;
        }
        default:
            targets.add(null);
            return new View(this);
        }
    }
}
