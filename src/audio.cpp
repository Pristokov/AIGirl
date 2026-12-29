// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "audio.hpp"
#include "platform.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <windows.h>
#include <mmsystem.h>
#elif defined(__APPLE__)
#include "platform/macos/macos_desktop.hpp"
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <string>
#include <vector>

namespace aigirl {
namespace {

std::filesystem::path get_sound_dir(bool for_write = false) {
    std::error_code ec;
#ifdef __APPLE__
    if (!for_write) {
        if (const auto res = macos_bundle_resources_dir(); !res.empty()) {
            const auto bundled = res / "sounds";
            if (std::filesystem::exists(bundled, ec)) return bundled;
        }
    }
#endif
    const auto exe = current_executable_path();
    if (!exe.empty()) {
        const auto beside = exe.parent_path() / "sounds";
        if (!for_write && std::filesystem::exists(beside, ec)) return beside;
        const auto rel = exe.parent_path().parent_path() / "sounds";
        if (!for_write && std::filesystem::exists(rel, ec)) return rel;
    }
    const std::filesystem::path home = utf8_to_path(user_home_dir());
    const std::filesystem::path app_p = home / "AIGirl" / "sounds";
    if (!for_write && std::filesystem::exists(app_p, ec)) return app_p;

#ifdef _WIN32
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local) {
        const auto local_p = utf8_to_path(local) / "AIGirl" / "sounds";
        std::filesystem::create_directories(local_p, ec);
        return local_p;
    }
#elif defined(__APPLE__)
    const auto mac_p = macos_app_support_dir() / "sounds";
    if (for_write || std::filesystem::exists(mac_p, ec)) {
        std::filesystem::create_directories(mac_p, ec);
        return mac_p;
    }
#endif
    const std::filesystem::path local_p = home / ".local" / "share" / "ai-girl" / "sounds";
    if (std::filesystem::exists(local_p, ec)) return local_p;

    std::filesystem::create_directories(app_p, ec);
    return app_p;
}

void write_wav_file(const std::filesystem::path& path, const std::vector<float>& samples, int sample_rate = 44100) {
    std::ofstream f(path, std::ios::binary);
    if (!f.is_open()) return;

    int num_samples = static_cast<int>(samples.size());
    int byte_rate = sample_rate * 2;
    int data_size = num_samples * 2;
    int chunk_size = 36 + data_size;

    f.write("RIFF", 4);
    f.write(reinterpret_cast<const char*>(&chunk_size), 4);
    f.write("WAVE", 4);

    f.write("fmt ", 4);
    uint32_t subchunk1_size = 16;
    uint16_t audio_format = 1;
    uint16_t num_channels = 1;
    uint32_t s_rate = sample_rate;
    uint32_t b_rate = byte_rate;
    uint16_t block_align = 2;
    uint16_t bits_per_sample = 16;

    f.write(reinterpret_cast<const char*>(&subchunk1_size), 4);
    f.write(reinterpret_cast<const char*>(&audio_format), 2);
    f.write(reinterpret_cast<const char*>(&num_channels), 2);
    f.write(reinterpret_cast<const char*>(&s_rate), 4);
    f.write(reinterpret_cast<const char*>(&b_rate), 4);
    f.write(reinterpret_cast<const char*>(&block_align), 2);
    f.write(reinterpret_cast<const char*>(&bits_per_sample), 2);

    f.write("data", 4);
    f.write(reinterpret_cast<const char*>(&data_size), 4);

    for (float s : samples) {
        if (s > 1.0f) s = 1.0f;
        if (s < -1.0f) s = -1.0f;
        int16_t val = static_cast<int16_t>(s * 32767.0f);
        f.write(reinterpret_cast<const char*>(&val), 2);
    }
}

constexpr int sample_rate = 44100;
constexpr double tau = 6.283185307179586;

double envelope(double t, double duration, double decay = 3.0) {
    const double attack = std::min(1.0, t / .012);
    const double release = std::clamp((duration - t) / .045, 0.0, 1.0);
    return .5 * (1.0 - std::cos(attack * tau / 2)) * release * release *
           std::exp(-decay * t / duration);
}

void add_chime(std::vector<float>& samples, double start, double duration,
               double frequency, double gain) {
    const int offset = static_cast<int>(start * sample_rate);
    const int count = static_cast<int>(duration * sample_rate);
    for (int i = 0; i < count && offset + i < static_cast<int>(samples.size()); ++i) {
        const double t = i / double(sample_rate);
        const double phase = tau * frequency * t;
        const double tone = std::sin(phase) + .13 * std::sin(phase * 2) * std::exp(-t * 18) +
                            .035 * std::sin(phase * 3) * std::exp(-t * 25);
        samples[offset + i] += static_cast<float>(gain * envelope(t, duration) * tone);
    }
}

void save_sound(const std::filesystem::path& directory, const char* name,
                std::vector<float> samples, bool overwrite) {
    const auto path = directory / (std::string(name) + ".wav");
    std::error_code ec;
    if (!overwrite && std::filesystem::exists(path, ec)) return;
    float peak = 0;
    for (const auto sample : samples) peak = std::max(peak, std::abs(sample));
    if (peak > .24f)
        for (auto& sample : samples) sample *= .24f / peak;
    write_wav_file(path, samples, sample_rate);
}

#ifdef _WIN32
using PcmBuffer = std::vector<float>;
using PcmPtr = std::shared_ptr<const PcmBuffer>;

uint16_t read_le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t read_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

PcmPtr decode_wav_mono_44100(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return nullptr;
    const auto sz = f.tellg();
    if (sz < 44 || sz > 16 * 1024 * 1024) return nullptr;
    std::vector<uint8_t> raw(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(raw.data()), sz)) return nullptr;

    if (std::memcmp(raw.data(), "RIFF", 4) != 0 || std::memcmp(raw.data() + 8, "WAVE", 4) != 0) {
        return nullptr;
    }

    uint16_t audio_format = 0;
    uint16_t channels = 0;
    uint32_t rate = 0;
    uint16_t bits = 0;
    const uint8_t* pcm_data = nullptr;
    uint32_t pcm_size = 0;

    size_t pos = 12;
    while (pos + 8 <= raw.size()) {
        const uint8_t* hdr = raw.data() + pos;
        const uint32_t chunk_size = read_le32(hdr + 4);
        pos += 8;
        if (pos + chunk_size > raw.size()) break;
        if (std::memcmp(hdr, "fmt ", 4) == 0 && chunk_size >= 16) {
            audio_format = read_le16(raw.data() + pos);
            channels = read_le16(raw.data() + pos + 2);
            rate = read_le32(raw.data() + pos + 4);
            bits = read_le16(raw.data() + pos + 14);
        } else if (std::memcmp(hdr, "data", 4) == 0) {
            pcm_data = raw.data() + pos;
            pcm_size = chunk_size;
        }
        pos += chunk_size + (chunk_size & 1u);
    }

    if (!pcm_data || pcm_size == 0 || channels == 0 || rate == 0 ||
        (audio_format != 1 && audio_format != 3)) {
        return nullptr;
    }
    const uint32_t bytes_per_sample = bits / 8u;
    if (bytes_per_sample == 0 ||
        (audio_format == 1 && bytes_per_sample != 1 && bytes_per_sample != 2 &&
         bytes_per_sample != 3 && bytes_per_sample != 4) ||
        (audio_format == 3 && bytes_per_sample != 4)) {
        return nullptr;
    }
    const size_t frame_bytes = static_cast<size_t>(channels) * bytes_per_sample;
    const size_t num_frames = pcm_size / frame_bytes;
    if (num_frames == 0) return nullptr;

    std::vector<float> mono(num_frames, 0.0f);
    for (size_t i = 0; i < num_frames; ++i) {
        float acc = 0.0f;
        for (uint16_t ch = 0; ch < channels; ++ch) {
            const uint8_t* sp = pcm_data + i * frame_bytes + ch * bytes_per_sample;
            float s = 0.0f;
            if (audio_format == 3) {
                std::memcpy(&s, sp, 4);
            } else if (bytes_per_sample == 1) {
                s = (static_cast<int>(sp[0]) - 128) / 128.0f;
            } else if (bytes_per_sample == 2) {
                const int16_t v = static_cast<int16_t>(read_le16(sp));
                s = v / 32768.0f;
            } else if (bytes_per_sample == 3) {
                int32_t v = static_cast<int32_t>(sp[0]) |
                            (static_cast<int32_t>(sp[1]) << 8) |
                            (static_cast<int32_t>(sp[2]) << 16);
                if (v & 0x00800000) v |= ~0x00FFFFFF;
                s = v / 8388608.0f;
            } else {
                const int32_t v = static_cast<int32_t>(read_le32(sp));
                s = static_cast<float>(v / 2147483648.0);
            }
            acc += s;
        }
        mono[i] = acc / static_cast<float>(channels);
    }

    if (rate == static_cast<uint32_t>(sample_rate)) {
        return std::make_shared<PcmBuffer>(std::move(mono));
    }
    const size_t out_frames = std::max<size_t>(
        1, static_cast<size_t>(std::llround(static_cast<double>(num_frames) * sample_rate / rate)));
    std::vector<float> resampled(out_frames, 0.0f);
    for (size_t i = 0; i < out_frames; ++i) {
        const double src_pos = static_cast<double>(i) * rate / sample_rate;
        const size_t i0 = std::min(num_frames - 1, static_cast<size_t>(src_pos));
        const size_t i1 = std::min(num_frames - 1, i0 + 1);
        const float frac = static_cast<float>(src_pos - static_cast<double>(i0));
        resampled[i] = mono[i0] + (mono[i1] - mono[i0]) * frac;
    }
    return std::make_shared<PcmBuffer>(std::move(resampled));
}

class WinAudioMixer {
public:
    ~WinAudioMixer() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    void play(const std::filesystem::path& path) {
        PcmPtr pcm = load_cached(path);
        if (!pcm || pcm->empty()) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (stop_) return;
        if (!thread_.joinable()) {
            thread_ = std::thread([this] { run(); });
        }
        if (voices_.size() >= kMaxVoices) {
            auto victim = std::find_if(voices_.begin(), voices_.end(), [](const Voice& v) {
                return !v.fading;
            });
            if (victim == voices_.end()) victim = voices_.begin();
            victim->fading = true;
            victim->fade_total = kFadeOutFrames;
            victim->fade_remaining = kFadeOutFrames;
        }
        voices_.push_back(Voice{std::move(pcm), 0, false, 0, 0});
        cv_.notify_one();
    }

private:
    static constexpr size_t kNumBuffers = 4;
    static constexpr size_t kFramesPerBuffer = 1024;
    static constexpr size_t kChannels = 2;
    static constexpr size_t kSamplesPerBuffer = kFramesPerBuffer * kChannels;
    static constexpr size_t kMaxVoices = 16;
    static constexpr size_t kFadeOutFrames = 128;

    struct CacheEntry {
        std::filesystem::file_time_type mtime{};
        uintmax_t size{};
        PcmPtr pcm;
    };

    struct Voice {
        PcmPtr pcm;
        size_t cursor{};
        bool fading{false};
        size_t fade_total{};
        size_t fade_remaining{};
    };

    PcmPtr load_cached(const std::filesystem::path& path) {
        std::error_code ec;
        const auto mtime = std::filesystem::last_write_time(path, ec);
        const auto size = std::filesystem::file_size(path, ec);
        if (ec) return nullptr;
        const std::string key = path_utf8(path);
        {
            std::lock_guard<std::mutex> lock(cache_mutex_);
            const auto it = cache_.find(key);
            if (it != cache_.end() && it->second.mtime == mtime && it->second.size == size) {
                return it->second.pcm;
            }
        }
        PcmPtr decoded = decode_wav_mono_44100(path);
        if (!decoded) return nullptr;
        std::lock_guard<std::mutex> lock(cache_mutex_);
        cache_[key] = CacheEntry{mtime, size, decoded};
        return decoded;
    }

    static int16_t soft_limit_to_s16(float mix) {
        const float mag = std::abs(mix);
        if (mag > 0.85f) {
            mix = std::copysign(0.85f + 0.15f * std::tanh((mag - 0.85f) / 0.15f), mix);
        }
        mix = std::clamp(mix, -1.0f, 1.0f);
        return static_cast<int16_t>(std::lround(mix * 32767.0f));
    }

    void run() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!event) return;

        HWAVEOUT hwo = nullptr;
        bool timer_boosted = false;
        std::array<WAVEHDR, kNumBuffers> hdrs{};
        std::array<std::vector<int16_t>, kNumBuffers> bufs;
        std::array<bool, kNumBuffers> prepared{};
        std::array<bool, kNumBuffers> in_flight{};
        size_t next_buf = 0;
        bool need_silence_tail = false;
        for (auto& b : bufs) b.assign(kSamplesPerBuffer, 0);

        const auto reclaim_completed = [&]() {
            if (!hwo) return;
            for (size_t i = 0; i < kNumBuffers; ++i) {
                if (in_flight[i] && (hdrs[i].dwFlags & WHDR_INQUEUE) == 0) {
                    in_flight[i] = false;
                }
            }
        };

        const auto count_in_flight = [&]() -> size_t {
            size_t count = 0;
            for (size_t i = 0; i < kNumBuffers; ++i) {
                if (in_flight[i]) ++count;
            }
            return count;
        };

        const auto close_device = [&]() {
            if (hwo) {
                waveOutReset(hwo);
                for (size_t i = 0; i < kNumBuffers; ++i) {
                    if (prepared[i]) {
                        waveOutUnprepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
                        prepared[i] = false;
                    }
                    hdrs[i] = {};
                    in_flight[i] = false;
                }
                waveOutClose(hwo);
                hwo = nullptr;
            }
            if (timer_boosted) {
                timeEndPeriod(1);
                timer_boosted = false;
            }
            next_buf = 0;
            need_silence_tail = false;
        };

        const auto open_device = [&]() -> bool {
            if (hwo) return true;
            if (!timer_boosted) {
                timer_boosted = (timeBeginPeriod(1) == TIMERR_NOERROR);
            }
            WAVEFORMATEX wfx{};
            wfx.wFormatTag = WAVE_FORMAT_PCM;
            wfx.nChannels = static_cast<WORD>(kChannels);
            wfx.nSamplesPerSec = static_cast<DWORD>(sample_rate);
            wfx.wBitsPerSample = 16;
            wfx.nBlockAlign = static_cast<WORD>(kChannels * sizeof(int16_t));
            wfx.nAvgBytesPerSec = static_cast<DWORD>(sample_rate) * wfx.nBlockAlign;
            if (waveOutOpen(&hwo, WAVE_MAPPER, &wfx,
                            reinterpret_cast<DWORD_PTR>(event), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
                hwo = nullptr;
                if (timer_boosted) {
                    timeEndPeriod(1);
                    timer_boosted = false;
                }
                return false;
            }
            for (size_t i = 0; i < kNumBuffers; ++i) {
                hdrs[i] = {};
                hdrs[i].lpData = reinterpret_cast<LPSTR>(bufs[i].data());
                hdrs[i].dwBufferLength = static_cast<DWORD>(kSamplesPerBuffer * sizeof(int16_t));
                if (waveOutPrepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                    close_device();
                    return false;
                }
                prepared[i] = true;
                in_flight[i] = false;
            }
            next_buf = 0;
            need_silence_tail = false;
            ResetEvent(event);
            return true;
        };

        for (;;) {
            reclaim_completed();
            bool has_voices = false;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                if (stop_) break;
                has_voices = !voices_.empty();
                if (!has_voices && !need_silence_tail && count_in_flight() == 0) {
                    if (!hwo) {
                        cv_.wait(lock, [this] { return stop_ || !voices_.empty(); });
                    } else {
                        const bool woke = cv_.wait_for(
                            lock, std::chrono::seconds(15),
                            [this] { return stop_ || !voices_.empty(); });
                        if (!woke && voices_.empty() && !stop_) {
                            lock.unlock();
                            close_device();
                            continue;
                        }
                    }
                    if (stop_) break;
                    has_voices = !voices_.empty();
                }
            }

            if (has_voices && !open_device()) {
                std::lock_guard<std::mutex> lock(mutex_);
                voices_.clear();
                need_silence_tail = false;
                continue;
            }

            if (!hwo) continue;

            bool write_failed = false;
            // Submit buffers in strict round-robin ring order without mutating driver-owned dwFlags.
            for (size_t submitted = 0; submitted < kNumBuffers; ++submitted) {
                reclaim_completed();
                const size_t idx = next_buf;
                if (in_flight[idx]) break;

                bool mix_audio = false;
                bool emit_silence = false;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (!voices_.empty()) {
                        mix_audio = true;
                        for (size_t f = 0; f < kFramesPerBuffer; ++f) {
                            float mix = 0.0f;
                            for (auto& v : voices_) {
                                if (v.cursor < v.pcm->size()) {
                                    float s = (*v.pcm)[v.cursor++];
                                    if (v.fading) {
                                        const float gain = v.fade_total > 0
                                            ? static_cast<float>(v.fade_remaining) / static_cast<float>(v.fade_total)
                                            : 0.0f;
                                        s *= gain;
                                        if (v.fade_remaining > 0) --v.fade_remaining;
                                    }
                                    mix += s;
                                }
                            }
                            const int16_t pcm16 = soft_limit_to_s16(mix);
                            bufs[idx][f * 2] = pcm16;
                            bufs[idx][f * 2 + 1] = pcm16;
                        }
                        voices_.erase(
                            std::remove_if(voices_.begin(), voices_.end(), [](const Voice& v) {
                                return v.cursor >= v.pcm->size() || (v.fading && v.fade_remaining == 0);
                            }),
                            voices_.end());
                        need_silence_tail = voices_.empty();
                    } else if (need_silence_tail) {
                        emit_silence = true;
                        std::fill(bufs[idx].begin(), bufs[idx].end(), int16_t{0});
                        need_silence_tail = false;
                    }
                }
                if (!mix_audio && !emit_silence) break;
                hdrs[idx].dwBufferLength = static_cast<DWORD>(kSamplesPerBuffer * sizeof(int16_t));
                in_flight[idx] = true;
                if (waveOutWrite(hwo, &hdrs[idx], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                    in_flight[idx] = false;
                    write_failed = true;
                    break;
                }
                next_buf = (next_buf + 1) % kNumBuffers;
            }
            if (write_failed) {
                close_device();
                continue;
            }
            if (count_in_flight() > 0) {
                WaitForSingleObject(event, 15);
            }
        }

        close_device();
        CloseHandle(event);
    }

    std::mutex cache_mutex_;
    std::unordered_map<std::string, CacheEntry> cache_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<Voice> voices_;
    bool stop_{false};
    std::thread thread_;
};

WinAudioMixer& win_mixer() {
    static WinAudioMixer instance;
    return instance;
}
#endif

} // namespace

void generate_sounds(bool overwrite) {
    const std::filesystem::path directory = get_sound_dir(true);

    {
        constexpr double duration = .30;
        std::vector<float> samples(static_cast<size_t>(duration * sample_rate));
        double phase = 0;
        for (size_t i = 0; i < samples.size(); ++i) {
            const double t = i / double(sample_rate);
            const double progress = t / duration;
            const double frequency = 440 + 130 * std::sin(progress * tau / 2) +
                                     9 * std::sin(tau * 19 * t);
            phase += tau * frequency / sample_rate;
            const double purr = .78 + .22 * std::sin(tau * 25 * t);
            samples[i] = static_cast<float>(.21 * envelope(t, duration, 1.4) * purr *
                (std::sin(phase) + .12 * std::sin(phase * 2)));
        }
        save_sound(directory, "petted", std::move(samples), overwrite);
    }

    {
        std::vector<float> samples(static_cast<size_t>(.38 * sample_rate));
        add_chime(samples, 0, .25, 587.33, .17);
        add_chime(samples, .065, .25, 739.99, .13);
        add_chime(samples, .13, .25, 880.00, .10);
        save_sound(directory, "switch", std::move(samples), overwrite);
    }

    {
        constexpr double duration = .20;
        std::vector<float> samples(static_cast<size_t>(duration * sample_rate));
        double phase = 0;
        for (size_t i = 0; i < samples.size(); ++i) {
            const double t = i / double(sample_rate);
            const double frequency = 190 + 300 * std::exp(-t * 24) +
                                     38 * std::sin(tau * 12 * t) * std::exp(-t * 18);
            phase += tau * frequency / sample_rate;
            samples[i] = static_cast<float>(.23 * envelope(t, duration, 2.2) *
                (std::sin(phase) + .08 * std::sin(phase * 2)));
        }
        save_sound(directory, "boing", std::move(samples), overwrite);
    }

    {
        std::vector<float> samples(static_cast<size_t>(.46 * sample_rate));
        add_chime(samples, 0, .28, 440.00, .18);
        add_chime(samples, .16, .30, 587.33, .16);
        save_sound(directory, "notify", std::move(samples), overwrite);
    }
}

void play_sound(const std::string& name, bool enabled) {
    if (!enabled) return;

    auto path = get_sound_dir(false) / (name + ".wav");
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        path = get_sound_dir(true) / (name + ".wav");
        if (!std::filesystem::is_regular_file(path, ec)) return;
    }

#ifdef _WIN32
    win_mixer().play(path);
#elif defined(__APPLE__)
    if (macos_play_sound(path.string())) return;
    // Fallback to afplay if NSSound fails in headless context.
    const auto path_str = path.string();
    const pid_t pid = ::fork();
    if (pid == 0) {
        const pid_t grand = ::fork();
        if (grand > 0) ::_exit(0);
        if (grand == 0) {
            const int null_fd = ::open("/dev/null", O_RDWR);
            if (null_fd >= 0) {
                ::dup2(null_fd, STDIN_FILENO);
                ::dup2(null_fd, STDOUT_FILENO);
                ::dup2(null_fd, STDERR_FILENO);
                if (null_fd > STDERR_FILENO) ::close(null_fd);
            }
            char* argv[] = {const_cast<char*>("/usr/bin/afplay"), const_cast<char*>(path_str.c_str()), nullptr};
            ::execv("/usr/bin/afplay", argv);
        }
        ::_exit(127);
    } else if (pid > 0) {
        int st = 0;
        ::waitpid(pid, &st, 0);
    }
#else
    const auto path_str = path.string();
    const auto spawn_player = [&](const char* player) -> bool {
        // Double-fork so the audio player is reparented to init (no zombies) without GLib.
        int err_pipe[2];
        if (::pipe(err_pipe) != 0) return false;
        ::fcntl(err_pipe[1], F_SETFD, FD_CLOEXEC);
        const pid_t pid = ::fork();
        if (pid < 0) {
            ::close(err_pipe[0]);
            ::close(err_pipe[1]);
            return false;
        }
        if (pid == 0) {
            ::close(err_pipe[0]);
            const pid_t grand = ::fork();
            if (grand < 0) {
                const char fail = 1;
                const auto ig = ::write(err_pipe[1], &fail, 1);
                (void)ig;
                ::_exit(1);
            }
            if (grand > 0) ::_exit(0);
            const int null_fd = ::open("/dev/null", O_RDWR);
            if (null_fd >= 0) {
                ::dup2(null_fd, STDIN_FILENO);
                ::dup2(null_fd, STDOUT_FILENO);
                ::dup2(null_fd, STDERR_FILENO);
                if (null_fd > STDERR_FILENO) ::close(null_fd);
            }
            char* argv[] = {const_cast<char*>(player), const_cast<char*>(path_str.c_str()), nullptr};
            ::execvp(player, argv);
            const char fail = 1;
            const auto ig = ::write(err_pipe[1], &fail, 1);
            (void)ig;
            ::_exit(127);
        }
        ::close(err_pipe[1]);
        int st = 0;
        ::waitpid(pid, &st, 0);
        char marker = 0;
        const ssize_t n = ::read(err_pipe[0], &marker, 1);
        ::close(err_pipe[0]);
        return n == 0;
    };
    if (!spawn_player("pw-play")) {
        spawn_player("paplay");
    }
#endif
}

} // namespace aigirl
