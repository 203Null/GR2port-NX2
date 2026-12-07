// SPDX-License-Identifier: GPL-2.0-or-later
#include "import-stdio.h"

#include <cstring>
#include <limits>

#include "core/libraries/libc_internal/printf.h"

namespace {
Gr2CheckPointer guest_readable;
void (*write_output)(const char*);
constexpr size_t MaxText = 4096;
constexpr size_t MaxPrinted = 65536;
struct BadArgument {};

struct GuestVaList : Common::VaList {
    void Check(const void* pointer, size_t bytes) const {
        const auto address = reinterpret_cast<uintptr_t>(pointer);
        if (!address || !guest_readable(address, bytes))
            throw BadArgument{};
    }

    unsigned StringLength(const char* text, size_t precision) const {
        const auto base = reinterpret_cast<uintptr_t>(text);
        const size_t limit = precision < MaxText ? precision : MaxText;
        for (size_t n = 0; n < limit; ++n) {
            if (base > std::numeric_limits<uintptr_t>::max() - n)
                throw BadArgument{};
            const auto* byte = reinterpret_cast<const char*>(base + n);
            Check(byte, 1);
            if (!*byte)
                return static_cast<unsigned>(n);
        }
        if (precision <= MaxText)
            return static_cast<unsigned>(precision);
        throw BadArgument{};
    }

    [[noreturn]] void Unsupported() const {
        throw BadArgument{};
    }
};

void CheckedOutput(char value, void* buffer, size_t index, size_t length) {
    if (index >= MaxPrinted)
        throw BadArgument{};
    Libraries::LibcInternal::_out_buffer(value, buffer, index, length);
}
}

extern "C" void gr2_stdio_configure(Gr2CheckPointer check, void (*emit)(const char*)) {
    guest_readable = check;
    write_output = emit;
}

extern "C" int gr2_guest_vprintf(const char* format, void* args) {
    try {
        GuestVaList list{};
        list.Check(args, sizeof(Common::VaList));
        std::memcpy(static_cast<Common::VaList*>(&list), args, sizeof(Common::VaList));
        if (list.gp_offset > 48 || list.gp_offset % 8 || list.fp_offset < 48 ||
            (list.fp_offset - 48) % 16)
            return -1;
        char local_format[MaxText + 1]{};
        const unsigned length = list.StringLength(format, static_cast<size_t>(-1));
        std::memcpy(local_format, format, length);
        char output[MaxText]{};
        const int count = Libraries::LibcInternal::_vsnprintf(
            CheckedOutput, output, local_format, &list, sizeof(output));
        if (count >= 0) {
            std::memcpy(args, static_cast<const Common::VaList*>(&list), sizeof(Common::VaList));
            write_output(output);
        }
        return count;
    } catch (const BadArgument&) {
        return -1;
    }
}
