// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// Android's side of a build of recompiled mode's libraries (core/recompiled/build.h), as the
// desktop's window runs one (launcher/qt/recompile.cpp): the app's activity unpacks the generator
// the APK holds and shows the build's window over the game's surface
// (android/src/.../Recompile.java), and the build's program runs from here, its output read for
// the window's step and bar.

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <string>
#include <thread>
#include <vector>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_system.h>
#include <fcntl.h>
#include <fmt/format.h>
#include <jni.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/logging/log.h"
#include "common/path_util.h"
#include "core/recompiled/build.h"
#include "launcher/launcher.h"

extern char** environ;

namespace Gr2Port::Launcher {

namespace {

using Core::Recompiled::Build::Job;

// How long a look at the build's output waits for more, in milliseconds.
constexpr int Poll = 100;
// How long a stopped build has to end.
constexpr std::chrono::milliseconds StopWait{5000};
// The bar's steps, as the desktop's window counts them: the build's steps before the compile fill
// the first tenth, the compile, by files, most of the rest.
constexpr int Steps = 1000;
constexpr int BeforeCompile = 100;
constexpr int Compiled = 950;
constexpr int StepBeforeCompile = 15;
// A bar without a length yet.
constexpr int Unknown = -1;
// The lines of the build's output that a failure shows.
constexpr size_t TailLines = 8;

// The window, which the activity shows: its methods, called from the build's thread.
class Window {
public:
    Window()
        : env{static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv())},
          activity{static_cast<jobject>(SDL_GetAndroidActivity())} {
        const jclass type = env->GetObjectClass(activity);
        unpack = env->GetMethodID(type, "unpackGenerator", "()Z");
        show = env->GetMethodID(type, "recompileShow", "([B)V");
        update = env->GetMethodID(type, "recompileUpdate", "([BI)V");
        cancelled = env->GetMethodID(type, "recompileCancelled", "()Z");
        hide = env->GetMethodID(type, "recompileHide", "()V");
        env->DeleteLocalRef(type);
    }

    ~Window() {
        Hide();
        env->DeleteLocalRef(activity);
    }

    void Show(const std::string& title) {
        const jbyteArray bytes = Bytes(title);
        env->CallVoidMethod(activity, show, bytes);
        env->DeleteLocalRef(bytes);
    }

    // The step the build is at, and the bar: value of Steps, or Unknown.
    void Step(const std::string& text, int value) {
        if (text == step && value == bar) {
            return;
        }
        step = text;
        bar = value;
        const jbyteArray bytes = Bytes(text);
        env->CallVoidMethod(activity, update, bytes, static_cast<jint>(value));
        env->DeleteLocalRef(bytes);
    }

    bool Cancelled() {
        return env->CallBooleanMethod(activity, cancelled) == JNI_TRUE;
    }

    void Hide() {
        env->CallVoidMethod(activity, hide);
    }

    // The generator's tree in the app's storage, from the APK. False when that fails.
    bool Unpack() {
        return env->CallBooleanMethod(activity, unpack) == JNI_TRUE;
    }

private:
    jbyteArray Bytes(const std::string& text) {
        const jbyteArray bytes = env->NewByteArray(static_cast<jsize>(text.size()));
        env->SetByteArrayRegion(bytes, 0, static_cast<jsize>(text.size()),
                                reinterpret_cast<const jbyte*>(text.data()));
        return bytes;
    }

    JNIEnv* env;
    jobject activity;
    jmethodID unpack;
    jmethodID show;
    jmethodID update;
    jmethodID cancelled;
    jmethodID hide;
    std::string step;
    int bar = Unknown - 1;
};

void Fail(Window& window, const std::string& text) {
    LOG_ERROR(Core, "Recompiled mode: {}", text);
    window.Hide();
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Gravity Rush 2", text.c_str(), nullptr);
}

// Starts the job's program with its output, standard and error, at the reading end of a pipe,
// which output receives. Returns the process, or -1 when it could not start.
pid_t Start(const Job& job, int& output) {
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) != 0) {
        return -1;
    }
    std::vector<std::string> arguments{Common::FS::PathToUTF8String(job.program)};
    arguments.insert(arguments.end(), job.arguments.begin(), job.arguments.end());
    // This process's variables, without those the job sets, then the job's.
    std::vector<std::string> variables;
    for (char** variable = environ; *variable != nullptr; ++variable) {
        const std::string_view entry{*variable};
        const std::string_view name = entry.substr(0, entry.find('='));
        if (std::ranges::none_of(job.environment,
                                 [&](const auto& set) { return set.first == name; })) {
            variables.emplace_back(entry);
        }
    }
    for (const auto& [name, value] : job.environment) {
        variables.push_back(name + "=" + value);
    }
    const auto pointers = [](std::vector<std::string>& strings) {
        std::vector<char*> result;
        for (std::string& string : strings) {
            result.push_back(string.data());
        }
        result.push_back(nullptr);
        return result;
    };
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, ends[1], STDERR_FILENO);
    pid_t process = -1;
    const int error = posix_spawn(&process, arguments[0].c_str(), &actions, nullptr,
                                  pointers(arguments).data(), pointers(variables).data());
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    if (error != 0) {
        LOG_ERROR(Core, "Recompiled mode: {} could not start: {}", arguments[0],
                  std::strerror(error));
        close(ends[0]);
        return -1;
    }
    output = ends[0];
    return process;
}

// Ends a build the player stopped: it ends its compiles with it on a SIGTERM, and is killed
// when it is still there after StopWait.
void Stop(pid_t process) {
    kill(process, SIGTERM);
    const auto until = std::chrono::steady_clock::now() + StopWait;
    int status = 0;
    while (waitpid(process, &status, WNOHANG) == 0) {
        if (std::chrono::steady_clock::now() >= until) {
            kill(process, SIGKILL);
            waitpid(process, &status, 0);
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{Poll});
    }
}

// A step the build prints ("== reading the executable"), as the window shows it.
std::string StepText(const std::string& line) {
    std::string text = line.substr(std::min<size_t>(line.size(), 3));
    if (!text.empty() && text[0] >= 'a' && text[0] <= 'z') {
        text[0] = static_cast<char>(text[0] - 'a' + 'A');
    }
    return text;
}

} // namespace

bool Recompile(const Job& job) {
    Window window;
    window.Show(job.title);
    window.Step("Unpacking the recompiler...", Unknown);
    if (!window.Unpack()) {
        Fail(window, "The recompiler could not be unpacked into the app's storage, which may be "
                     "full.");
        return false;
    }
    window.Step("Reading the game's files...", Unknown);
    if (!job.prepare()) {
        Fail(window, "The game's files could not be read for the recompilation. The log in the "
                     "userdata folder tells more.");
        return false;
    }
    if (window.Cancelled()) {
        return false;
    }

    int output = -1;
    const pid_t process = Start(job, output);
    if (process < 0) {
        Fail(window, fmt::format("{} could not start for the recompilation.",
                                 Common::FS::PathToUTF8String(job.program)));
        return false;
    }
    std::ofstream log{job.log, std::ios::binary};
    std::deque<std::string> tail;
    std::string pending;
    std::string step = "Reading the game's files...";
    int value = 0;
    const auto take = [&](const std::string& line) {
        // Written at once: a build that the system ends leaves what it had printed.
        log << line << std::endl;
        tail.push_back(line);
        if (tail.size() > TailLines) {
            tail.pop_front();
        }
        int done = 0;
        int files = 0;
        char after = 0;
        // A file compiled: "   12/203 (40 s)".
        if (line.starts_with(' ') &&
            std::sscanf(line.c_str(), " %d/%d %c", &done, &files, &after) == 3 && after == '(') {
            value = BeforeCompile + (Compiled - BeforeCompile) * done / std::max(files, 1);
            step = fmt::format("Compiling: {} of {} files", done, files);
        } else if (line.starts_with("== compiling")) {
            value = BeforeCompile;
            step = StepText(line);
        } else if (line.starts_with("== linking")) {
            value = Compiled;
            step = "Linking the libraries...";
        } else if (line.starts_with("== ")) {
            value = std::min(value + StepBeforeCompile, std::max(value, BeforeCompile));
            step = StepText(line);
        }
        window.Step(step, value);
    };
    window.Step(step, value);
    for (;;) {
        pollfd waiting{.fd = output, .events = POLLIN, .revents = 0};
        if (poll(&waiting, 1, Poll) > 0) {
            char buffer[4096];
            const ssize_t count = read(output, buffer, sizeof(buffer));
            if (count == 0 || (count < 0 && errno != EINTR)) {
                // The build and its compiles ended.
                break;
            }
            if (count > 0) {
                pending.append(buffer, static_cast<size_t>(count));
                for (size_t end; (end = pending.find('\n')) != std::string::npos;
                     pending.erase(0, end + 1)) {
                    take(pending.substr(0, end));
                }
            }
        }
        if (window.Cancelled()) {
            Stop(process);
            close(output);
            return false;
        }
    }
    close(output);
    if (!pending.empty()) {
        take(pending);
    }
    log.close();
    int status = 0;
    waitpid(process, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        std::string lines;
        for (const std::string& line : tail) {
            lines += line + '\n';
        }
        Fail(window,
             fmt::format("The recompilation failed. Its output is in\n{}\n\nIts last lines:\n{}",
                         Common::FS::PathToUTF8String(job.log), lines));
        return false;
    }
    if (!job.install()) {
        Fail(window, "The recompiled libraries could not be put in place. The log in the "
                     "userdata folder tells more.");
        return false;
    }
    window.Step(step, Steps);
    return true;
}

} // namespace Gr2Port::Launcher
