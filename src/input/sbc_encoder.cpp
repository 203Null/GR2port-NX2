// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

#include "input/sbc_encoder.h"

namespace Input {

namespace {

constexpr int Subbands = 8;
constexpr int Blocks = 16;
constexpr int Bitpool = 48;

using Table = std::array<std::array<int, Subbands>, 2>;

// clang-format off
/// Taps 0 to 40 of the 80-tap prototype filter in the A2DP specification. Tap 80 - i equals
/// tap i.
constexpr std::array<float, 41> Prototype{
    0.0f,             1.56575398E-04f,  3.43256425E-04f,  5.54620202E-04f,  8.23919506E-04f,
    1.13992507E-03f,  1.47640169E-03f,  1.78371725E-03f,  2.01182542E-03f,  2.10371989E-03f,
    1.99454554E-03f,  1.61656283E-03f,  9.02154502E-04f,  -1.78805361E-04f, -1.64973098E-03f,
    -3.49717454E-03f, -5.65949473E-03f, -8.02941163E-03f, -1.04584443E-02f, -1.27472335E-02f,
    -1.46525263E-02f, -1.59045603E-02f, -1.62208471E-02f, -1.53184106E-02f, -1.29371806E-02f,
    -8.85757540E-03f, -2.92408442E-03f, 4.91578024E-03f,  1.46404076E-02f,  2.61098752E-02f,
    3.90751381E-02f,  5.31873032E-02f,  6.79989431E-02f,  8.29847578E-02f,  9.75753918E-02f,
    1.11196689E-01f,  1.23264548E-01f,  1.33264415E-01f,  1.40753505E-01f,  1.45389847E-01f,
    1.46955068E-01f
};
// clang-format on

struct Tables {
    std::array<float, 80> window;
    std::array<std::array<float, 16>, Subbands> matrix;

    Tables() {
        for (int i = 0; i < 80; ++i) {
            const float tap = Prototype[std::min(i, 80 - i)];
            // The analysis window flips the prototype's sign every 16 taps.
            window[i] = (i / 16) % 2 == 0 ? tap : -tap;
        }
        for (int k = 0; k < Subbands; ++k) {
            for (int i = 0; i < 16; ++i) {
                matrix[k][i] =
                    static_cast<float>(std::cos((k + 0.5) * (i - 4) * std::numbers::pi / 8));
            }
        }
    }
};

/// The smallest scale factor whose range, 2^(scale + 1) either side of zero, holds the peak.
int ScaleFactor(float peak) {
    int scale = 0;
    while (scale < 15 && peak >= static_cast<float>(2 << scale)) {
        ++scale;
    }
    return scale;
}

/// Bits of each subband by the SNR method for two channels. The decoder runs the same steps on
/// the scale factors, so they follow the specification exactly.
Table Allocate(const Table& need) {
    int max_need = 0;
    for (const auto& channel : need) {
        max_need = std::max(max_need, *std::max_element(channel.begin(), channel.end()));
    }
    int bitcount = 0;
    int slicecount = 0;
    int bitslice = max_need + 1;
    do {
        --bitslice;
        bitcount += slicecount;
        slicecount = 0;
        for (const auto& channel : need) {
            for (const int n : channel) {
                if (n > bitslice + 1 && n < bitslice + 16) {
                    ++slicecount;
                } else if (n == bitslice + 1) {
                    slicecount += 2;
                }
            }
        }
    } while (bitcount + slicecount < Bitpool);
    if (bitcount + slicecount == Bitpool) {
        bitcount += slicecount;
        --bitslice;
    }

    Table bits{};
    for (int ch = 0; ch < 2; ++ch) {
        for (int sb = 0; sb < Subbands; ++sb) {
            const int n = need[ch][sb];
            bits[ch][sb] = n < bitslice + 2 ? 0 : std::min(n - bitslice, 16);
        }
    }
    // Both passes take channel 0 then channel 1 of each subband in turn.
    for (int ch = 0, sb = 0; bitcount < Bitpool && sb < Subbands; sb += ch, ch ^= 1) {
        if (bits[ch][sb] >= 2 && bits[ch][sb] < 16) {
            ++bits[ch][sb];
            ++bitcount;
        } else if (need[ch][sb] == bitslice + 1 && Bitpool > bitcount + 1) {
            bits[ch][sb] = 2;
            bitcount += 2;
        }
    }
    for (int ch = 0, sb = 0; bitcount < Bitpool && sb < Subbands; sb += ch, ch ^= 1) {
        if (bits[ch][sb] < 16) {
            ++bits[ch][sb];
            ++bitcount;
        }
    }
    return bits;
}

/// CRC-8 with polynomial x^8 + x^4 + x^3 + x^2 + 1, most significant bit first.
u8 Crc8(u8 crc, u8 byte) {
    crc ^= byte;
    for (int i = 0; i < 8; ++i) {
        crc = static_cast<u8>((crc & 0x80) != 0 ? (crc << 1) ^ 0x1D : crc << 1);
    }
    return crc;
}

/// Writes fields most significant bit first into a zeroed buffer.
struct BitWriter {
    u8* data;
    int bit = 0;

    void Put(u32 value, int count) {
        for (int i = count - 1; i >= 0; --i, ++bit) {
            if (((value >> i) & 1) != 0) {
                data[bit / 8] |= static_cast<u8>(0x80 >> (bit % 8));
            }
        }
    }
};

} // Anonymous namespace

void SbcEncoder::Encode(const float* left, const float* right, u8* frame) {
    static const Tables tables;

    // Subband samples by block, channel and subband, at 16-bit sample scale.
    float samples[Blocks][2][Subbands];
    for (int blk = 0; blk < Blocks; ++blk) {
        for (int ch = 0; ch < 2; ++ch) {
            const float* input = (ch == 0 ? left : right) + blk * Subbands;
            auto& x = history[ch];
            std::memmove(x.data() + Subbands, x.data(), (x.size() - Subbands) * sizeof(float));
            for (int i = 0; i < Subbands; ++i) {
                x[Subbands - 1 - i] = input[i] * 32768.0f;
            }
            float y[16];
            for (int i = 0; i < 16; ++i) {
                y[i] = 0.0f;
                for (int j = 0; j < 80; j += 16) {
                    y[i] += tables.window[i + j] * x[i + j];
                }
            }
            for (int k = 0; k < Subbands; ++k) {
                float sum = 0.0f;
                for (int i = 0; i < 16; ++i) {
                    sum += tables.matrix[k][i] * y[i];
                }
                samples[blk][ch][k] = sum;
            }
        }
    }

    // A joined subband carries the mid (L + R) / 2 and side (L - R) / 2 when their scale factors
    // add up to less. The last subband is never joined.
    Table scale{};
    u8 join = 0;
    for (int sb = 0; sb < Subbands; ++sb) {
        float peak[2]{};
        float joint_peak[2]{};
        for (int blk = 0; blk < Blocks; ++blk) {
            const float l = samples[blk][0][sb];
            const float r = samples[blk][1][sb];
            peak[0] = std::max(peak[0], std::abs(l));
            peak[1] = std::max(peak[1], std::abs(r));
            joint_peak[0] = std::max(joint_peak[0], std::abs(l + r) / 2);
            joint_peak[1] = std::max(joint_peak[1], std::abs(l - r) / 2);
        }
        scale[0][sb] = ScaleFactor(peak[0]);
        scale[1][sb] = ScaleFactor(peak[1]);
        const int mid = ScaleFactor(joint_peak[0]);
        const int side = ScaleFactor(joint_peak[1]);
        if (sb == Subbands - 1 || mid + side >= scale[0][sb] + scale[1][sb]) {
            continue;
        }
        join |= static_cast<u8>(0x80 >> sb);
        scale[0][sb] = mid;
        scale[1][sb] = side;
        for (int blk = 0; blk < Blocks; ++blk) {
            const float l = samples[blk][0][sb];
            const float r = samples[blk][1][sb];
            samples[blk][0][sb] = (l + r) / 2;
            samples[blk][1][sb] = (l - r) / 2;
        }
    }

    std::memset(frame, 0, FrameBytes);
    frame[0] = 0x9C;
    frame[1] = 0x7F; // 32 kHz, 16 blocks, joint stereo, SNR allocation, 8 subbands
    frame[2] = Bitpool;
    BitWriter writer{frame + 4};
    writer.Put(join, 8);
    for (const auto& channel : scale) {
        for (const int factor : channel) {
            writer.Put(factor, 4);
        }
    }
    // The header CRC covers bytes 1 and 2, the join bits and the scale factors.
    u8 crc = Crc8(Crc8(0x0F, frame[1]), frame[2]);
    for (int i = 4; i < 13; ++i) {
        crc = Crc8(crc, frame[i]);
    }
    frame[3] = crc;

    const Table bits = Allocate(scale);
    for (int blk = 0; blk < Blocks; ++blk) {
        for (int ch = 0; ch < 2; ++ch) {
            for (int sb = 0; sb < Subbands; ++sb) {
                if (bits[ch][sb] == 0) {
                    continue;
                }
                const int levels = (1 << bits[ch][sb]) - 1;
                const float range = static_cast<float>(2 << scale[ch][sb]);
                const int level = static_cast<int>(
                    std::floor((samples[blk][ch][sb] / range + 1.0f) * levels / 2));
                writer.Put(std::clamp(level, 0, levels - 1), bits[ch][sb]);
            }
        }
    }
}

} // namespace Input
