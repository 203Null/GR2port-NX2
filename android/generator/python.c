// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// Python as a program, for recompiled mode's generator on Android: python.org's Python for
// Android is a library alone, libpython, which an app is meant to load. This is that library's
// main, linked to it, beside it among the APK's native libraries.

int Py_BytesMain(int argc, char** argv);

int main(int argc, char** argv) {
    return Py_BytesMain(argc, argv);
}
