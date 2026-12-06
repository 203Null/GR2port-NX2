// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string_view>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "common/path_util.h"
#include "core/address_space.h"
#include "core/emulator_settings.h"
#include "core/game_check/game_check.h"
#include "core/recompiled/build.h"

namespace Core::Recompiled::Build {

namespace {

namespace fs = std::filesystem;

// The game's files the generator reads, at their places in the dump: the executable and the
// modules that recompiled mode loads as libraries.
constexpr std::array GameFiles{
    "eboot.bin",
    "sce_module/libc.prx",
    "sce_module/libSceFios2.prx",
    "sce_module/libSceJobManager.prx",
    "sce_module/libSceNpToolkit.prx",
    "sysdata/libSceSecure.prx",
};

// What a build of the libraries leaves in its library folder, and the target it builds for.
constexpr std::array Libraries{
    "librecomp.so",           "libc.prx.so",
    "libSceFios2.prx.so",     "libSceJobManager.prx.so",
    "libSceNpToolkit.prx.so", "libSceSecure.prx.so",
    "library.json",
};
#ifdef __ANDROID__
constexpr std::string_view Target = "aarch64-linux-android";
#else
constexpr std::string_view Target = "arm64-apple-macos";
#endif

// Set by RestartForHookCode for the start it makes ("dumped"), and by that start for its own
// load of the hook code ("built"), which then does not start again.
constexpr const char* RestartVariable = "GR2PORT_HOOK_CODE";

// The generator's tree: in a Mac's app, Contents/Resources/recompiler, with digest.txt, a hash of
// all of it, which the app's packaging writes. An Android app holds the tree packed, with the
// compiler and the Python that a device lacks, and its activity unpacks it into the app's
// storage for a build.
fs::path Generator() {
#ifdef __ANDROID__
    const char* const code = std::getenv("GR2PORT_CODE_DIR");
    return fs::path{code != nullptr ? code : ""} / "recompiler";
#else
    return Common::FS::GetExecutableFile().parent_path().parent_path() / "Resources" / "recompiler";
#endif
}

fs::path Builder() {
    return Generator() / "src" / "core" / "recompiled" / "build-library.py";
}

// The generator's work folder: its tools, the objects it compiled and, during a build, the game's
// files and the generated C. On Android it is in the app's own cache, which its activity names.
fs::path Work() {
#ifdef __ANDROID__
    if (const char* const cache = std::getenv("GR2PORT_CACHE_DIR")) {
        return fs::path{cache} / "recompile";
    }
#endif
    return Common::FS::GetUserPath(Common::FS::PathType::CacheDir) / "recompile";
}

fs::path HookFolder() {
    return Folder() / "hooks";
}

fs::path PendingHookCode() {
    return HookFolder() / "pending";
}

std::string ReadText(const fs::path& path) {
    std::ifstream file{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

// The hash of the generator's tree, or nothing when the app carries none. An Android app's
// activity names it, since its tree is there only once a build unpacked it.
std::string Digest() {
#ifdef __ANDROID__
    const char* const digest = std::getenv("GR2PORT_GENERATOR");
    return digest != nullptr ? digest : "";
#else
    return fs::exists(Builder()) ? ReadText(Generator() / "digest.txt") : "";
#endif
}

// What the libraries are made from besides the game: the generator's tree, and the address the
// executable loads at, which their code holds as a constant.
std::string Stamp() {
    return fmt::format("{}image base {:#x}\n", Digest(), ExecutableLoadBase);
}

bool CanBuild() {
    return EmulatorSettings.GetRecompiledLibrary().empty() && !Digest().empty();
}

bool Ready() {
    for (const char* name : Libraries) {
        if (!fs::exists(Folder() / name)) {
            return false;
        }
    }
    return ReadText(Folder() / "built.txt") == Stamp();
}

std::string Shown(const fs::path& path) {
    return Common::FS::PathToUTF8String(path);
}

// Moves from to to, over a file there, also to another volume.
bool Move(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::rename(from, to, ec);
    if (!ec) {
        return true;
    }
    if (!fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec)) {
        LOG_ERROR(Core, "Recompiled mode: {} could not be put at {}: {}", Shown(from), Shown(to),
                  ec.message());
        return false;
    }
    fs::remove(from, ec);
    return true;
}

// Apple's compiler and Python, of the Command Line Tools, whatever a terminal's PATH names
// first, and no compiled Python files written into the app. On Android, the Python of the
// generator's tree, which finds its library from its home.
std::vector<std::pair<std::string, std::string>> Environment() {
#ifdef __ANDROID__
    return {{"PYTHONHOME", Shown(Generator() / "toolchain" / "python")},
            {"PYTHONDONTWRITEBYTECODE", "1"}};
#else
    return {{"PATH", "/usr/bin:/bin:/usr/sbin:/sbin"}, {"PYTHONDONTWRITEBYTECODE", "1"}};
#endif
}

fs::path Python() {
#ifdef __ANDROID__
    return Generator() / "toolchain" / "bin" / "python3";
#else
    return "/usr/bin/python3";
#endif
}

// What the builder is told besides the build: on Android its compiler, Android's headers and
// libraries for it, and the generator's programs, which a device cannot compile for itself.
std::vector<std::string> Toolchain() {
#ifdef __ANDROID__
    const fs::path toolchain = Generator() / "toolchain";
    return {"--toolchain", Shown(toolchain),        "--sysroot", Shown(toolchain / "sysroot"),
            "--tools",     Shown(toolchain / "bin")};
#else
    return {};
#endif
}

bool ExtractGame(const fs::path& game) {
    std::error_code ec;
    fs::remove_all(game, ec);
    for (const char* path : GameFiles) {
        const std::vector<std::vector<u8>> copies = Gr2Port::GameCheck::Files(path);
        if (copies.empty()) {
            LOG_ERROR(Core, "Recompiled mode: the game has no {}", path);
            return false;
        }
        // The first copy is the update's, which the game runs.
        const fs::path out = game / path;
        fs::create_directories(out.parent_path(), ec);
        std::ofstream file{out, std::ios::binary};
        file.write(reinterpret_cast<const char*>(copies[0].data()),
                   static_cast<std::streamsize>(copies[0].size()));
        if (!file) {
            LOG_ERROR(Core, "Recompiled mode: {} could not be written", Shown(out));
            return false;
        }
    }
    return true;
}

Job LibrariesJob() {
    const fs::path work = Work();
    const fs::path game = work / "game";
    Job job;
    job.title = "Recompiling Gravity Rush 2";
    job.prepare = [game] { return ExtractGame(game); };
    job.program = Python();
    job.arguments = {Shown(Builder()),
                     "--game",
                     Shown(game),
                     "--work",
                     Shown(work),
                     "--target",
                     std::string{Target},
                     "--image-base",
                     fmt::format("{:#x}", ExecutableLoadBase),
                     "--progress",
                     "--stop-with-parent"};
    const std::vector<std::string> toolchain = Toolchain();
    job.arguments.insert(job.arguments.end(), toolchain.begin(), toolchain.end());
    job.environment = Environment();
    job.log = Common::FS::GetUserPath(Common::FS::PathType::LogDir) / "recompile.txt";
    job.install = [work, game] {
        std::error_code ec;
        fs::create_directories(Folder(), ec);
        // A stop halfway leaves libraries without a stamp, which the next start builds again.
        fs::remove(Folder() / "built.txt", ec);
        // The hook code's libraries of the last generator: the starts that need them build them.
        fs::remove_all(HookFolder(), ec);
        const fs::path built = work / fmt::format("library-{}", Target);
        for (const char* name : Libraries) {
            if (!Move(built / name, Folder() / name)) {
                return false;
            }
        }
        // What the generator read and wrote, which a later build makes again, goes. The objects
        // stay: that build compiles only the files whose C changed.
        for (const char* made : {"gen", "scan", "modules", "eboot.elf"}) {
            fs::remove_all(work / "build" / made, ec);
        }
        fs::remove_all(game, ec);
        std::ofstream stamp{Folder() / "built.txt", std::ios::binary};
        stamp << Stamp();
        return static_cast<bool>(stamp);
    };
    return job;
}

Job HookCodeJob() {
    const fs::path work = Work();
    Job job;
    job.title = "Recompiling the hook code for these settings";
    job.prepare = [] { return true; };
    job.program = Python();
    job.arguments = {Shown(Builder()),    "--hook-code", Shown(PendingHookCode()), "--work",
                     Shown(work),         "--target",    std::string{Target},      "--progress",
                     "--stop-with-parent"};
    const std::vector<std::string> toolchain = Toolchain();
    job.arguments.insert(job.arguments.end(), toolchain.begin(), toolchain.end());
    job.environment = Environment();
    job.log = Common::FS::GetUserPath(Common::FS::PathType::LogDir) / "recompile.txt";
    job.install = [work] {
        // The next free name: 1.so, 2.so and on.
        int number = 1;
        while (fs::exists(HookFolder() / fmt::format("{}.so", number))) {
            ++number;
        }
        if (!Move(work / "hooks" / "hooks.so", HookFolder() / fmt::format("{}.so", number))) {
            return false;
        }
        std::error_code ec;
        fs::remove(PendingHookCode().replace_extension(".bin"), ec);
        fs::remove(PendingHookCode().replace_extension(".txt"), ec);
        return true;
    };
    return job;
}

} // namespace

fs::path Folder() {
#ifdef __ANDROID__
    // Android loads code only from the app's internal storage, which its activity names.
    if (const char* const code = std::getenv("GR2PORT_CODE_DIR")) {
        return fs::path{code} / "recompiled";
    }
#endif
    return Common::FS::GetExecutableDirectory() / "recompiled";
}

std::optional<Job> Needed() {
    if (!CanBuild()) {
        return std::nullopt;
    }
    if (!Ready()) {
        return LibrariesJob();
    }
    if (fs::exists(PendingHookCode().replace_extension(".bin")) &&
        fs::exists(PendingHookCode().replace_extension(".txt"))) {
        return HookCodeJob();
    }
    return std::nullopt;
}

Job HookCode() {
    return HookCodeJob();
}

std::optional<fs::path> HookDump() {
    const char* const restart = std::getenv(RestartVariable);
    if (!CanBuild() || (restart != nullptr && std::string_view{restart} == "built")) {
        return std::nullopt;
    }
    std::error_code ec;
    fs::create_directories(HookFolder(), ec);
    return PendingHookCode();
}

void RestartForHookCode() {
    setenv(RestartVariable, "dumped", 1);
    LOG_INFO(Core,
             "Recompiled mode: the hook code is saved at {}, and the executable starts "
             "again to build its library",
             Shown(PendingHookCode()));
    Common::Log::Flush();
    Common::FS::RestartExecutable();
    unsetenv(RestartVariable);
    LOG_ERROR(Core, "Recompiled mode: the executable could not start again");
}

bool RestartedForHookCode() {
    const char* const restart = std::getenv(RestartVariable);
    if (restart == nullptr || std::string_view{restart} != "dumped") {
        return false;
    }
    setenv(RestartVariable, "built", 1);
    return true;
}

} // namespace Core::Recompiled::Build
