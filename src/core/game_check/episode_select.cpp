// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstring>
#include <string>

#include "common/logging/log.h"
#include "core/game_check/episode_select.h"
#include "core/game_check/game_patches.h"

namespace Gr2Port::EpisodeSelect {

namespace {

using Core::FileSys::FileStat;
using Core::FileSys::IFile;

constexpr std::string_view ArgsPath = "/app0/args.txt";

// The game's command line: the dump's own words without -disable_sce_dbg, which the game reads and
// ignores, with "-region Free" for the dump's region and, if episode_select is true,
// "-enter_world LaunchScript free_all_comp" for the dump's "-enter_world LaunchScript root", the
// launch script that opens the episode select with every episode complete. The game splits the
// line at spaces, returns and line feeds, and a separator after a separator starts a word, so the
// words take one space each.
constexpr std::string ArgsLine(std::string_view dump, bool episode_select) {
    constexpr std::string_view Separators{" \r\n\0", 4};
    constexpr std::string_view World = "-enter_world LaunchScript free_all_comp";
    std::string line;
    const auto add = [&line](std::string_view word) {
        line += line.empty() ? "" : " ";
        line += word;
    };
    bool world = false;
    int skipped = 0;
    for (size_t at = dump.find_first_not_of(Separators); at != std::string_view::npos;) {
        const size_t end = std::min(dump.find_first_of(Separators, at), dump.size());
        const std::string_view word = dump.substr(at, end - at);
        at = dump.find_first_not_of(Separators, end);
        if (skipped > 0) {
            --skipped;
        } else if (word == "-region") {
            add("-region Free");
            skipped = 1;
        } else if (episode_select && word == "-enter_world") {
            add(World);
            world = true;
            skipped = 2;
        } else if (word != "-disable_sce_dbg") {
            add(word);
        }
    }
    if (episode_select && !world) {
        add(World);
    }
    return line + "\r\n";
}

// The US dump's args.txt gives the line its player made by hand.
static_assert(ArgsLine("-region A -disable_sce_dbg -enter_world LaunchScript root -contentid "
                       "UP9000-CUSA03694_00-GRAVITYRUSH20000\r\n",
                       true) == "-region Free -enter_world LaunchScript free_all_comp -contentid "
                                "UP9000-CUSA03694_00-GRAVITYRUSH20000\r\n");
static_assert(ArgsLine("-region A -disable_sce_dbg -enter_world LaunchScript root -contentid "
                       "UP9000-CUSA03694_00-GRAVITYRUSH20000\r\n",
                       false) == "-region Free -enter_world LaunchScript root -contentid "
                                 "UP9000-CUSA03694_00-GRAVITYRUSH20000\r\n");
static_assert(ArgsLine("-region J", true) ==
              "-region Free -enter_world LaunchScript free_all_comp\r\n");

// The changed args.txt: its bytes in memory, the dump's file for the rest of a stat.
class ArgsFile final : public IFile {
public:
    ArgsFile(std::unique_ptr<IFile> dump, std::string bytes)
        : m_dump{std::move(dump)}, m_bytes{std::move(bytes)} {}

    s64 Read(void* dst, u64 size) override {
        if (m_pos >= m_bytes.size()) {
            return 0;
        }
        const u64 count = std::min<u64>(size, m_bytes.size() - m_pos);
        std::memcpy(dst, m_bytes.data() + m_pos, count);
        m_pos += count;
        return static_cast<s64>(count);
    }

    s64 Write(const void*, u64) override {
        return -1;
    }

    bool Seek(s64 offset, Common::FS::SeekOrigin origin) override {
        s64 start = 0;
        switch (origin) {
        case Common::FS::SeekOrigin::SetOrigin:
            break;
        case Common::FS::SeekOrigin::CurrentPosition:
            start = static_cast<s64>(m_pos);
            break;
        case Common::FS::SeekOrigin::End:
            start = static_cast<s64>(Size());
            break;
        }
        if (start + offset < 0) {
            return false;
        }
        m_pos = static_cast<u64>(start + offset);
        return true;
    }

    u64 Tell() const override {
        return m_pos;
    }

    u64 Size() const override {
        return m_bytes.size();
    }

    bool Flush() override {
        return true;
    }

    bool IsOpen() const override {
        return true;
    }

    std::optional<std::filesystem::path> GetMetadataHostPath() const override {
        return m_dump->GetMetadataHostPath();
    }

    void Stat(FileStat& out) override {
        m_dump->Stat(out);
        out.size = Size();
    }

private:
    std::unique_ptr<IFile> m_dump;
    std::string m_bytes;
    u64 m_pos{};
};

} // namespace

std::unique_ptr<IFile> WrapArgs(std::string_view guest_path, std::unique_ptr<IFile> file) {
    if (guest_path != ArgsPath || !file || !file->IsOpen()) {
        return file;
    }
    std::string dump(file->Size(), '\0');
    if (file->Read(dump.data(), dump.size()) != static_cast<s64>(dump.size())) {
        LOG_ERROR(Loader, "GR2port: could not read the dump's args.txt");
        file->Seek(0, Common::FS::SeekOrigin::SetOrigin);
        return file;
    }
    std::string line =
        ArgsLine(dump, GamePatches::IsEnabled(GamePatches::EpisodeSelectPatch, {}, false));
    LOG_INFO(Loader, "GR2port: the game reads args.txt as \"{}\"",
             std::string_view{line}.substr(0, line.size() - 2));
    return std::make_unique<ArgsFile>(std::move(file), std::move(line));
}

} // namespace Gr2Port::EpisodeSelect
