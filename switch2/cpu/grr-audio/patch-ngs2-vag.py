#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Patch ps4_ngs2.cpp to decode Sony VAG ADPCM (0x1c) and route rack 0x4002 (CustomSubmixer)."""

import re
import sys
from pathlib import Path


def replace_exact(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    if count != 1:
        raise RuntimeError(f"Expected 1 occurrence for {label}, found {count}")
    return text.replace(old, new, 1)


def extract_vag_coefs(header_path: Path) -> str:
    content = header_path.read_text(encoding="utf-8")
    m = re.search(r"VagCoefs\[128\]\[4\]\s*=\s*(\{.*?\});", content, re.S)
    if not m:
        raise RuntimeError(f"Could not find VagCoefs[128][4] in {header_path}")
    return f"static constexpr int16_t kVagCoefs[128][4] = {m.group(1)};\n"


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit(f"Usage: {sys.argv[0]} <ps4_ngs2.cpp> <ngs2_vag_coefs.h>")
    cpp_path = Path(sys.argv[1])
    coefs_path = Path(sys.argv[2])

    src = cpp_path.read_text(encoding="utf-8")
    coefs_def = extract_vag_coefs(coefs_path)

    src = replace_exact(
        src,
        "namespace {\n\n",
        "namespace {\n\n" + coefs_def + "\n",
        "inject kVagCoefs",
    )

    src = replace_exact(
        src,
        "enum class Decoder {\n    None,\n    Pcm16,\n    Pcm24,\n    Atrac9,\n};",
        "enum class Decoder {\n    None,\n    Pcm16,\n    Pcm24,\n    Vag,\n    Atrac9,\n};",
        "Decoder::Vag",
    )

    src = replace_exact(
        src,
        "    // ATRAC9 decoder and its place in the current superframe.\n",
        "    float vag_history[MaxChannels][4] = {};\n    // ATRAC9 decoder and its place in the current superframe.\n",
        "Sampler::vag_history",
    )

    src = replace_exact(
        src,
        "    case ORBIS_NGS2_RACK_ID_SUBMIXER: return RackKind::Submixer;\n",
        "    case ORBIS_NGS2_RACK_ID_SUBMIXER:\n    case 0x4002u: return RackKind::Submixer;\n",
        "KindOfRack 0x4002",
    )

    src = replace_exact(
        src,
        "    Sampler& s = v.sampler;\n    s.decoder = Decoder::None;\n",
        "    Sampler& s = v.sampler;\n    s.decoder = Decoder::None;\n    memset(s.vag_history, 0, sizeof(s.vag_history));\n",
        "SetupSampler reset vag_history",
    )

    src = replace_exact(
        src,
        "    case ORBIS_NGS2_WAVEFORM_TYPE_PCM_I24L: s.decoder = Decoder::Pcm24; break;\n",
        "    case ORBIS_NGS2_WAVEFORM_TYPE_PCM_I24L: s.decoder = Decoder::Pcm24; break;\n    case 0x1cu: s.decoder = Decoder::Vag; break;\n",
        "SetupSampler 0x1c",
    )

    src = replace_exact(
        src,
        "    if (s.decoder == Decoder::Atrac9) {\n",
        "    if (s.decoder == Decoder::Vag) {\n        memset(s.vag_history, 0, sizeof(s.vag_history));\n    }\n    if (s.decoder == Decoder::Atrac9) {\n",
        "OpenPass vag reset",
    )

    decode_vag_fn = """static void DecodeVag(Sampler& s, const QueuedBlock& q, const uint8_t* data, uint32_t channels) {
    const uint32_t frame_bytes = 16u * channels;
    const uint32_t left = q.block.dataSize - s.byte;
    if (left < frame_bytes) {
        s.decoded_bytes += left;
        s.byte = q.block.dataSize;
        return;
    }
    const uint8_t* src = data + s.byte;
    float* out = g_ngs2.scratch;
    for (uint32_t ch = 0; ch < channels; ++ch) {
        const uint8_t* frame = src + 16u * ch;
        const uint32_t shift = frame[0] & 15u;
        const uint32_t flag = frame[1] & 15u;
        const uint32_t index = (frame[0] >> 4) | (frame[1] & 0xf0u);
        const int16_t* coefs = kVagCoefs[index < 128u ? index : 0u];
        float* history = s.vag_history[ch];
        for (uint32_t i = 0; i < 28u; ++i) {
            float sample = 0.0f;
            if (flag < 7u) {
                const uint32_t nibble = (frame[2u + i / 2u] >> ((i & 1u) * 4u)) & 15u;
                const int32_t code = (int32_t)((int16_t)(nibble << 12)) >> shift;
                sample = (float)code * (1.0f / 32768.0f);
                for (uint32_t tap = 0; tap < 4u; ++tap) {
                    sample += history[tap] * ((float)coefs[tap] / 8192.0f);
                }
            }
            history[3] = history[2];
            history[2] = history[1];
            history[1] = history[0];
            history[0] = sample;
            out[(size_t)i * channels + ch] = sample;
        }
    }
    s.byte += frame_bytes;
    s.decoded_bytes += frame_bytes;
    PushSamples(s, q, out, 28u, channels);
}

"""

    src = replace_exact(
        src,
        "static void DecodeAtrac9(",
        decode_vag_fn + "static void DecodeAtrac9(",
        "inject DecodeVag",
    )

    src = replace_exact(
        src,
        "    if (s.decoder == Decoder::Atrac9) DecodeAtrac9(v, q, data);\n    else DecodePcm(s, q, data, v.channels);",
        "    if (s.decoder == Decoder::Atrac9) DecodeAtrac9(v, q, data);\n    else if (s.decoder == Decoder::Vag) DecodeVag(s, q, data, v.channels);\n    else DecodePcm(s, q, data, v.channels);",
        "DecodeStep dispatch",
    )

    cpp_path.write_text(src, encoding="utf-8")


if __name__ == "__main__":
    main()
