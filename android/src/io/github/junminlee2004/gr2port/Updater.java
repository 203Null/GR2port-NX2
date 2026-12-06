// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.junminlee2004.gr2port;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.net.Uri;
import android.util.Log;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

// The launcher's updater, the desktop launcher's (src/launcher/updater.cpp) for Android. When the
// launcher opens it asks GitHub for GR2port's latest stable release, and when the player agrees
// it downloads the APK of that release's zip and opens it in Android's installer, which asks the
// player once more, puts the APK in place of this build and offers to open it.
final class Updater {
    private static final String TAG = "GR2port";
    private static final String GITHUB = "https://api.github.com/repos/junminlee2004/GR2port";
    // A release holds a zip for each system, which its name's ending tells; Android's holds the
    // APK.
    private static final String ZIP_ENDING = "Android.zip";
    private static final String APK_ENDING = ".apk";
    // The type of an APK, by which Android picks its installer for one.
    static final String APK_TYPE = "application/vnd.android.package-archive";
    // The address Android's installer reads the downloaded APK at (UpdateProvider).
    private static final Uri APK =
        Uri.parse("content://io.github.junminlee2004.gr2port.update/update.apk");

    // A stable release whose build is ahead of this one.
    static final class Release {
        // The release's title, and its notes as GitHub shows them: in HTML.
        String name;
        String notes;
        // The address of the zip for Android.
        String zip = "";
    }

    // A download as its window shows it.
    static final class Download {
        volatile long received;
        // Below 0 while the server has not told it.
        volatile long size = -1;
        // The window sets it to end the download.
        volatile boolean stopped;
    }

    // Counts what is read of a download.
    private static final class Counted extends FilterInputStream {
        private final Download download;

        Counted(InputStream in, Download download) {
            super(in);
            this.download = download;
        }

        @Override
        public int read() throws IOException {
            int value = super.read();
            if (value >= 0) {
                download.received++;
            }
            return value;
        }

        @Override
        public int read(byte[] bytes, int offset, int length) throws IOException {
            int count = super.read(bytes, offset, length);
            if (count > 0) {
                download.received += count;
            }
            return count;
        }
    }

    private Updater() {}

    // The downloaded APK, in the app's cache.
    static File apk(Context context) {
        return new File(context.getCacheDir(), "update.apk");
    }

    private static HttpURLConnection open(String address) throws IOException {
        HttpURLConnection connection = (HttpURLConnection) new URL(address).openConnection();
        connection.setConnectTimeout(5000);
        connection.setReadTimeout(10000);
        // GitHub answers no request without a User-Agent.
        connection.setRequestProperty("User-Agent", "GR2port");
        return connection;
    }

    // GitHub's answer to a request of its API, or null.
    private static JSONObject ask(String path) {
        HttpURLConnection connection = null;
        try {
            connection = open(GITHUB + path);
            // A text written in Markdown comes rendered: a release's notes in body_html.
            connection.setRequestProperty("Accept", "application/vnd.github.html+json");
            if (connection.getResponseCode() != 200) {
                Log.i(TAG, "No answer from GitHub to " + path + ": "
                    + connection.getResponseCode());
                return null;
            }
            ByteArrayOutputStream answer = new ByteArrayOutputStream();
            try (InputStream in = connection.getInputStream()) {
                byte[] bytes = new byte[1 << 16];
                for (int count = in.read(bytes); count >= 0; count = in.read(bytes)) {
                    answer.write(bytes, 0, count);
                }
            }
            return new JSONObject(new String(answer.toByteArray(), StandardCharsets.UTF_8));
        } catch (IOException | JSONException e) {
            Log.i(TAG, "No answer from GitHub to " + path + ": " + e);
            return null;
        } finally {
            if (connection != null) {
                connection.disconnect();
            }
        }
    }

    // The text of a field; empty for a field that is missing or holds none.
    private static String text(JSONObject object, String field) {
        return object.isNull(field) ? "" : object.optString(field);
    }

    // Asks GitHub for the latest stable release; pre-releases do not count. The answer is the
    // release when its build is ahead of this one, whose commit build is, and null otherwise or
    // when GitHub does not answer. It waits for GitHub: not for the main thread.
    static Release check(Context context, String build) {
        // Android installs an APK over the app only when the same key signed both: a release's
        // APK goes over a release build, not over a debug build, whose key is its machine's.
        if (build.isEmpty()
            || (context.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0) {
            return null;
        }
        // The last update's download is of no use to the build it made.
        apk(context).delete();
        // GitHub's latest release is the newest that is neither a pre-release nor a draft.
        JSONObject latest = ask("/releases/latest");
        if (latest == null) {
            return null;
        }
        Release release = new Release();
        release.name = text(latest, "name");
        release.notes = text(latest, "body_html");
        JSONArray assets = latest.optJSONArray("assets");
        for (int i = 0; assets != null && i < assets.length(); i++) {
            JSONObject asset = assets.optJSONObject(i);
            String name = asset == null ? "" : text(asset, "name");
            if (!name.endsWith(ZIP_ENDING)) {
                continue;
            }
            // The workflow names a zip after its build's commit: this build's zip is this build.
            if (name.contains(build.substring(0, Math.min(build.length(), 8)))) {
                return null;
            }
            release.zip = text(asset, "browser_download_url");
        }
        if (release.zip.isEmpty()) {
            return null;
        }
        // The release is ahead when its tag's commit descends from this build's.
        String tag = text(latest, "tag_name");
        JSONObject compared = ask("/compare/" + build + "..." + tag);
        if (compared == null || !text(compared, "status").equals("ahead")) {
            return null;
        }
        Log.i(TAG, "Release " + tag + " is ahead of this build");
        return release;
    }

    // Downloads release's zip and writes its APK, as it arrives, to the app's cache. Returns
    // whether the APK is there whole. It waits for the download: not for the main thread.
    static boolean download(Context context, Release release, Download download) {
        HttpURLConnection connection = null;
        try {
            // GitHub sends the download on to the server that holds the file.
            connection = open(release.zip);
            if (connection.getResponseCode() != 200) {
                throw new IOException("status " + connection.getResponseCode());
            }
            download.size = connection.getContentLengthLong();
            try (ZipInputStream zip =
                    new ZipInputStream(new Counted(connection.getInputStream(), download))) {
                ZipEntry entry = zip.getNextEntry();
                while (entry != null && (entry.isDirectory()
                        || !entry.getName().endsWith(APK_ENDING))) {
                    entry = zip.getNextEntry();
                }
                if (entry == null) {
                    throw new IOException("no APK in the zip");
                }
                try (OutputStream apk = new FileOutputStream(apk(context))) {
                    byte[] bytes = new byte[1 << 16];
                    for (int count = zip.read(bytes); count >= 0; count = zip.read(bytes)) {
                        if (download.stopped) {
                            return false;
                        }
                        apk.write(bytes, 0, count);
                    }
                }
            }
            return true;
        } catch (IOException e) {
            Log.e(TAG, "The update's download ended: " + e);
            return false;
        } finally {
            if (connection != null) {
                connection.disconnect();
            }
        }
    }

    // Opens the downloaded APK in Android's installer, over activity, which is on the screen:
    // Android lets no app in the background open a window.
    static void install(Activity activity) {
        activity.startActivity(new Intent(Intent.ACTION_VIEW)
            .setDataAndType(APK, APK_TYPE)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
    }
}
