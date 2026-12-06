// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// For the generator's programs on Android, in place of the C library's ftell: Android's writes
// what the file's buffer holds at every call, and the generator asks where it is in the C it
// writes at each instruction, which made its run ten times a desktop's.

#include <stdio.h>
#include <stdio_ext.h>
#include <unistd.h>

long ftell(FILE* file) {
    if (__fwriting(file)) {
        // Where the written part ends, and what the buffer holds after it.
        const off_t written = lseek(fileno(file), 0, SEEK_CUR);
        if (written >= 0) {
            return (long)(written + (off_t)__fpending(file));
        }
    }
    return (long)ftello(file);
}
