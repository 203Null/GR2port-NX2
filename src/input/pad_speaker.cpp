// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_hidapi.h>
#include <SDL3/SDL_stdinc.h>
#include <opus.h>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "common/thread.h"
#include "core/emulator_settings.h"
#include "core/libraries/audio/audioout.h"
#include "input/controller.h"
#include "input/pad_speaker.h"
#include "input/sbc_encoder.h"

namespace Input::PadSpeaker {

namespace {

using Clock = std::chrono::steady_clock;

enum class Model { DualShock4, DualSense };

/// Input past 100 ms at 48 kHz drops its oldest samples, so the pad keeps time with the picture.
constexpr size_t MaxBuffered = 4800;

struct Lane {
    Lane(SDL_Gamepad* pad_, Model model_, SDL_hid_device* hid_)
        : pad{pad_}, model{model_}, hid{hid_} {}

    ~Lane() {
        if (thread.joinable()) {
            thread.request_stop();
            thread.join();
        }
        SDL_hid_close(hid);
    }

    SDL_Gamepad* const pad;
    const Model model;
    SDL_hid_device* const hid;
    /// Guarded by the registry's mutex.
    bool streaming = false;
    std::atomic<bool> failed{false};
    std::jthread thread;

    /// Guards the members below it, which the stream thread reads.
    std::mutex mutex;
    /// Mono input at 48 kHz, oldest first.
    std::vector<float> samples;
    /// DualShock 4 report bytes: rumble at bytes 6 and 7, and the lightbar once known.
    std::array<u8, 2> rumble{};
    std::optional<std::array<u8, 3>> led;
    bool effects_changed = false;
};

struct Registry {
    std::mutex mutex;
    std::vector<std::unique_ptr<Lane>> lanes;

    Lane* Find(SDL_Gamepad* pad) {
        const auto it = std::ranges::find_if(
            lanes, [pad](const std::unique_ptr<Lane>& lane) { return lane->pad == pad; });
        return it == lanes.end() ? nullptr : it->get();
    }
};

Registry& GetRegistry() {
    // Never destroyed: stream threads run until the process ends.
    static auto* const registry = new Registry;
    return *registry;
}

std::optional<Model> WirelessSonyModel(SDL_Gamepad* pad) {
    constexpr u16 SonyVendor = 0x054C;
    if (SDL_GetGamepadConnectionState(pad) != SDL_JOYSTICK_CONNECTION_WIRELESS ||
        SDL_GetGamepadVendor(pad) != SonyVendor) {
        return std::nullopt;
    }
    switch (SDL_GetGamepadProduct(pad)) {
    case 0x05C4: // DualShock 4
    case 0x09CC: // DualShock 4, second model
        return Model::DualShock4;
    case 0x0CE6: // DualSense
    case 0x0DF2: // DualSense Edge
        return Model::DualSense;
    default:
        return std::nullopt;
    }
}

/// The pad speaker port plays on the pad while its output device is the default one.
bool PlaysOnPad() {
    const std::string device = EmulatorSettings.GetAudioBackend() == AudioBackend::OpenAL
                                   ? EmulatorSettings.GetOpenALPadSpkOutputDevice()
                                   : EmulatorSettings.GetSDLPadSpkOutputDevice();
    return device.empty() || device == "Default Device";
}

bool TakesEffects(const Lane& lane) {
    return lane.model == Model::DualShock4 && lane.streaming && !lane.failed;
}

/// Bluetooth output reports end in a CRC-32 of the HID header byte 0xA2 and the report.
template <size_t N>
void Seal(std::array<u8, N>& report) {
    constexpr u8 Header = 0xA2;
    const u32 crc = SDL_crc32(SDL_crc32(0, &Header, 1), report.data(), N - 4);
    for (size_t i = 0; i < 4; ++i) {
        report[N - 4 + i] = static_cast<u8>(crc >> (8 * i));
    }
}

/// Writes reports to the pad. A stream ends after two seconds of failed writes.
struct Writer {
    SDL_hid_device* hid;
    Clock::time_point last_ok = Clock::now();

    template <size_t N>
    bool Send(const std::array<u8, N>& report) {
        if (SDL_hid_write(hid, report.data(), N) >= 0) {
            last_ok = Clock::now();
            return true;
        }
        return Clock::now() - last_ok < std::chrono::seconds(2);
    }
};

/// Sleeps to the next tick. After a stall it starts again from now rather than send a burst.
void WaitTick(Clock::time_point& next, Clock::duration period) {
    next += period;
    const auto now = Clock::now();
    if (now > next + period) {
        next = now;
    }
    if (next > now) {
        Common::AccurateSleep(next - now, nullptr, false);
    }
}

/// Takes one tick of input, or silence while less has come.
template <size_t N>
void Take(Lane& lane, std::array<float, N>& input) {
    if (lane.samples.size() < N) {
        input.fill(0.0f);
        return;
    }
    std::copy_n(lane.samples.begin(), N, input.begin());
    lane.samples.erase(lane.samples.begin(), lane.samples.begin() + N);
}

/// Report 0x11 turns the DualShock 4's speaker on and carries its rumble and lightbar.
std::array<u8, 78> DualShock4Control(const Lane& lane) {
    std::array<u8, 78> report{};
    report[0] = 0x11;
    report[1] = 0xC4;                   // HID with CRC, input every 4 ms as SDL sets it
    report[2] = 0xA0;                   // audio on
    report[3] = lane.led ? 0x83 : 0x81; // rumble, speaker volume, lightbar once known
    report[6] = lane.rumble[0];
    report[7] = lane.rumble[1];
    if (lane.led) {
        std::ranges::copy(*lane.led, report.begin() + 8);
    }
    report[24] = 0x4F; // speaker volume, the pad's top step
    Seal(report);
    return report;
}

/// Report 0x17 carries four SBC frames, 16 ms at 32 kHz, to the speaker.
void DualShock4Audio(std::array<u8, 462>& report, SbcEncoder& encoder,
                     const std::array<float, 512>& mono, u16 frame_number) {
    report.fill(0);
    report[0] = 0x17;
    report[1] = 0x44; // stream, input every 4 ms
    report[2] = 0xA0; // audio on, input reports go on
    report[3] = static_cast<u8>(frame_number);
    report[4] = static_cast<u8>(frame_number >> 8);
    report[5] = 0x02; // speaker
    for (int f = 0; f < 4; ++f) {
        const float* samples = mono.data() + f * SbcEncoder::FrameSamples;
        encoder.Encode(samples, samples, report.data() + 6 + f * SbcEncoder::FrameBytes);
    }
    Seal(report);
}

void RunDualShock4(Lane& lane, const std::stop_token& stop) {
    Common::SetCurrentThreadName("GR2port:PadSpeaker");
    constexpr auto Period = std::chrono::milliseconds(16);
    SbcEncoder encoder;
    std::array<float, 768> input{};
    std::array<float, 512> mono{};
    std::array<u8, 462> audio{};
    u16 frame_number = 0;
    Writer writer{lane.hid};
    auto next = Clock::now();
    // Ticks -2 and -1 send silence at once, so the pad holds 32 ms in hand for a late write.
    for (int tick = -2; !stop.stop_requested(); ++tick) {
        const bool lead = tick < 0;
        if (tick > 0) {
            WaitTick(next, Period);
        }
        std::optional<std::array<u8, 78>> control;
        {
            std::scoped_lock lock{lane.mutex};
            if (lane.effects_changed) {
                control = DualShock4Control(lane);
                lane.effects_changed = false;
            }
            if (lead) {
                input.fill(0.0f);
            } else {
                Take(lane, input);
            }
        }
        // 768 samples at 48 kHz become 512 at 32 kHz by linear interpolation.
        for (int m = 0; m < 256; ++m) {
            mono[2 * m] = input[3 * m];
            mono[2 * m + 1] = (input[3 * m + 1] + input[3 * m + 2]) / 2;
        }
        DualShock4Audio(audio, encoder, mono, frame_number);
        frame_number += 4;
        if ((control && !writer.Send(*control)) || !writer.Send(audio)) {
            LOG_WARNING(Input, "Pad speaker stream stopped: {}", SDL_GetError());
            lane.failed = true;
            return;
        }
    }
}

/// Routes the DualSense's audio to its speaker through SDL's effects report.
void RouteDualSenseToSpeaker(SDL_Gamepad* pad) {
    std::array<u8, 47> effects{};
    effects[0] = 0xA0;  // speaker volume and audio path are set
    effects[1] = 0x80;  // speaker preamp is set
    effects[5] = 0x64;  // speaker volume
    effects[7] = 0x30;  // audio path: speaker
    effects[37] = 0x03; // speaker preamp gain
    if (!SDL_SendGamepadEffect(pad, effects.data(), static_cast<int>(effects.size()))) {
        LOG_WARNING(Input, "DualSense speaker route failed: {}", SDL_GetError());
    }
}

/// Report 0x35 carries a session packet and one 10 ms Opus frame to the speaker.
void DualSenseAudio(std::array<u8, 334>& report, const std::array<u8, 200>& opus_frame, u8 seq,
                    u8 counter) {
    report.fill(0);
    report[0] = 0x35;
    report[1] = static_cast<u8>(seq << 4);
    report[2] = 0x91; // session packet, 7 bytes
    report[3] = 7;
    report[4] = 0xFE; // microphone closed
    report[9] = 48;   // audio buffer length
    report[10] = counter;
    report[11] = 0x93; // speaker packet
    report[12] = static_cast<u8>(opus_frame.size());
    std::ranges::copy(opus_frame, report.begin() + 13);
    Seal(report);
}

void RunDualSense(Lane& lane, const std::stop_token& stop) {
    Common::SetCurrentThreadName("GR2port:PadSpeaker");
    // One report each 512 samples at 48 kHz, which the pad plays as one 480-sample frame: each
    // tick's input is pressed into 480 samples to keep its pitch.
    constexpr auto Period = std::chrono::nanoseconds(32'000'000) / 3;
    int error = 0;
    const std::unique_ptr<OpusEncoder, decltype(&opus_encoder_destroy)> encoder{
        opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, &error), opus_encoder_destroy};
    if (!encoder) {
        LOG_ERROR(Input, "Opus encoder failed: {}", opus_strerror(error));
        lane.failed = true;
        return;
    }
    // A constant 160 kbit/s fills the report's 200-byte frame slot.
    opus_encoder_ctl(encoder.get(), OPUS_SET_BITRATE(160000));
    opus_encoder_ctl(encoder.get(), OPUS_SET_VBR(0));

    std::array<float, 512> input{};
    std::array<float, 960> stereo{};
    std::array<u8, 200> opus_frame{};
    std::array<u8, 334> audio{};
    u8 seq = 0;
    u8 counter = 0;
    Writer writer{lane.hid};
    auto next = Clock::now();
    while (!stop.stop_requested()) {
        WaitTick(next, Period);
        {
            std::scoped_lock lock{lane.mutex};
            Take(lane, input);
        }
        for (int k = 0; k < 480; ++k) {
            const int i = k * 16 / 15;
            const float frac = static_cast<float>(k * 16 % 15) / 15;
            const float sample = input[i] + (input[i + 1] - input[i]) * frac;
            stereo[2 * k] = sample;
            stereo[2 * k + 1] = sample;
        }
        const auto slot = static_cast<opus_int32>(opus_frame.size());
        int result = opus_encode_float(encoder.get(), stereo.data(), 480, opus_frame.data(), slot);
        if (result >= 0 && result < slot) {
            result = opus_packet_pad(opus_frame.data(), result, slot);
        }
        if (result < 0) {
            LOG_ERROR(Input, "Opus encode failed: {}", opus_strerror(result));
            lane.failed = true;
            return;
        }
        DualSenseAudio(audio, opus_frame, seq, counter);
        seq = (seq + 1) & 0x0F;
        ++counter;
        if (!writer.Send(audio)) {
            LOG_WARNING(Input, "Pad speaker stream stopped: {}", SDL_GetError());
            lane.failed = true;
            return;
        }
    }
}

/// Starts the stream on the first pad speaker samples. The registry's mutex is held.
void Start(Lane& lane) {
    lane.streaming = true;
    if (lane.model == Model::DualSense) {
        RouteDualSenseToSpeaker(lane.pad);
        lane.thread = std::jthread{[&lane](std::stop_token stop) { RunDualSense(lane, stop); }};
        return;
    }
    // SDL's rumble stops, so SDL sends no report that turns the speaker off.
    SDL_RumbleGamepad(lane.pad, 0, 0, 0);
    {
        std::scoped_lock lock{lane.mutex};
        lane.effects_changed = true;
    }
    lane.thread = std::jthread{[&lane](std::stop_token stop) { RunDualShock4(lane, stop); }};
}

/// Mixes the port's buffer to mono at the port's volume and the volume slider.
void Push(Lane& lane, const Libraries::AudioOut::PortOut& port) {
    const auto& format = port.format_info;
    const u32 stride = format.num_channels;
    const u32 mixed = std::min(stride, 2u); // front left and right
    float gain = 0.0f;
    for (u32 ch = 0; ch < stride; ++ch) {
        gain = std::max(gain, static_cast<float>(port.volume[ch]) /
                                  Libraries::AudioOut::ORBIS_AUDIO_OUT_VOLUME_0DB);
    }
    gain *= EmulatorSettings.GetVolumeSlider() * 0.01f / mixed;

    std::scoped_lock lock{lane.mutex};
    for (u32 frame = 0; frame < port.buffer_frames; ++frame) {
        float sum = 0.0f;
        for (u32 ch = 0; ch < mixed; ++ch) {
            const u32 at = frame * stride + ch;
            sum += format.is_float ? static_cast<const float*>(port.output_buffer)[at]
                                   : static_cast<const s16*>(port.output_buffer)[at] / 32768.0f;
        }
        lane.samples.push_back(sum * gain);
    }
    if (lane.samples.size() > MaxBuffered) {
        lane.samples.erase(lane.samples.begin(),
                           lane.samples.end() - static_cast<std::ptrdiff_t>(MaxBuffered));
    }
}

} // Anonymous namespace

void Attach(SDL_Gamepad* pad) {
    const auto model = WirelessSonyModel(pad);
    if (!model) {
        return;
    }
    const char* path = SDL_GetGamepadPath(pad);
    SDL_hid_device* hid = path ? SDL_hid_open_path(path) : nullptr;
    if (!hid) {
        LOG_WARNING(Input, "No pad speaker stream for {}: {}", SDL_GetGamepadName(pad),
                    SDL_GetError());
        return;
    }
    LOG_INFO(Input, "Pad speaker sound can play on {}", SDL_GetGamepadName(pad));
    auto& registry = GetRegistry();
    std::scoped_lock lock{registry.mutex};
    registry.lanes.push_back(std::make_unique<Lane>(pad, *model, hid));
}

void Detach(SDL_Gamepad* pad) {
    std::unique_ptr<Lane> lane;
    {
        auto& registry = GetRegistry();
        std::scoped_lock lock{registry.mutex};
        const auto it = std::ranges::find_if(
            registry.lanes, [pad](const std::unique_ptr<Lane>& l) { return l->pad == pad; });
        if (it == registry.lanes.end()) {
            return;
        }
        lane = std::move(*it);
        registry.lanes.erase(it);
    }
    // The lane's destructor ends its thread and closes its handle, outside the registry's lock.
}

bool Output(const Libraries::AudioOut::PortOut& port) {
    if (port.type != Libraries::AudioOut::OrbisAudioOutPort::PadSpk || !PlaysOnPad()) {
        return false;
    }
    const auto index = GameControllers::GetControllerIndexFromUserID(port.userId);
    if (!index) {
        return false;
    }
    SDL_Gamepad* pad = (*Common::Singleton<GameControllers>::Instance())[*index]->m_sdl_gamepad;
    auto& registry = GetRegistry();
    std::scoped_lock lock{registry.mutex};
    Lane* lane = registry.Find(pad);
    if (!lane || lane->failed) {
        return false;
    }
    if (!lane->streaming) {
        Start(*lane);
    }
    Push(*lane, port);
    return true;
}

bool Rumble(SDL_Gamepad* pad, u16 low, u16 high, u32 duration_ms) {
    auto& registry = GetRegistry();
    std::scoped_lock lock{registry.mutex};
    if (Lane* lane = registry.Find(pad); lane && lane->model == Model::DualShock4) {
        std::scoped_lock lane_lock{lane->mutex};
        // SDL's DualShock 4 layout: the high frequency motor at byte 6, the low one at byte 7.
        const std::array<u8, 2> rumble{static_cast<u8>(high >> 8), static_cast<u8>(low >> 8)};
        lane->effects_changed |= rumble != lane->rumble;
        lane->rumble = rumble;
        if (TakesEffects(*lane)) {
            return true;
        }
    }
    return SDL_RumbleGamepad(pad, low, high, duration_ms);
}

bool SetLed(SDL_Gamepad* pad, u8 r, u8 g, u8 b) {
    auto& registry = GetRegistry();
    std::scoped_lock lock{registry.mutex};
    if (Lane* lane = registry.Find(pad); lane && lane->model == Model::DualShock4) {
        std::scoped_lock lane_lock{lane->mutex};
        const std::array<u8, 3> led{r, g, b};
        lane->effects_changed |= lane->led != led;
        lane->led = led;
        if (TakesEffects(*lane)) {
            return true;
        }
    }
    return SDL_SetGamepadLED(pad, r, g, b);
}

} // namespace Input::PadSpeaker
