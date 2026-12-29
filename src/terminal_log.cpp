// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "terminal_log.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <string>

#ifdef _WIN32
#include <io.h>
#define AIGIRL_ISATTY _isatty
#define AIGIRL_FILENO _fileno
#else
#include <unistd.h>
#define AIGIRL_ISATTY isatty
#define AIGIRL_FILENO fileno
#endif

namespace aigirl {
namespace {

std::atomic<bool> g_enabled{false};
std::atomic<bool> g_color{false};
std::mutex g_log_mutex;
const auto g_start_steady = std::chrono::steady_clock::now();

std::string lower_copy(const char* raw) {
    std::string out;
    if (!raw) return out;
    for (const char* p = raw; *p; ++p) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
    }
    return out;
}

const char* level_color(std::string_view level) {
    if (level == "ERROR") return "\033[1;31m";
    if (level == "WARN")  return "\033[1;33m";
    if (level == "EVENT") return "\033[1;36m";
    if (level == "STAT")  return "\033[1;35m";
    if (level == "DEBUG") return "\033[0;90m";
    return "\033[1;32m";
}

} // namespace

void configure_terminal_log(TerminalLogMode mode) {
    const bool stderr_tty = AIGIRL_ISATTY(AIGIRL_FILENO(stderr)) != 0;
    bool enable = false;
    if (mode == TerminalLogMode::ON) {
        enable = true;
    } else if (mode == TerminalLogMode::OFF) {
        enable = false;
    } else {
        const std::string env = lower_copy(std::getenv("AIGIRL_LOG"));
        if (env == "1" || env == "true" || env == "yes" || env == "on") {
            enable = true;
        } else if (env == "0" || env == "false" || env == "no" || env == "off") {
            enable = false;
        } else {
            enable = stderr_tty;
        }
    }

    const char* no_color = std::getenv("NO_COLOR");
    const bool use_color = stderr_tty && (!no_color || !*no_color);
    g_color.store(use_color, std::memory_order_relaxed);
    g_enabled.store(enable, std::memory_order_release);
}

bool terminal_log_enabled() {
    return g_enabled.load(std::memory_order_acquire);
}

double terminal_uptime_sec() {
    const auto now = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(now - g_start_steady).count();
}

void terminal_log(std::string_view level, std::string_view tag, std::string_view message) {
    if (!terminal_log_enabled()) return;

    const auto sys_now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(sys_now.time_since_epoch()) % 1000;
    const std::time_t tt = std::chrono::system_clock::to_time_t(sys_now);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &tt);
#else
    localtime_r(&tt, &tm_buf);
#endif

    char ts[32];
    std::snprintf(ts, sizeof(ts), "%02d:%02d:%02d.%03d",
                  tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec, static_cast<int>(ms.count()));

    const std::string lvl_str(level);
    const std::string tag_str(tag);
    const bool color = g_color.load(std::memory_order_relaxed);

    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (color) {
        std::fprintf(stderr, "\033[0;90m[%s]\033[0m %s[%-5s]\033[0m \033[1;34m[%-9s]\033[0m %.*s\n",
                     ts, level_color(level), lvl_str.c_str(), tag_str.c_str(),
                     static_cast<int>(message.size()), message.data());
    } else {
        std::fprintf(stderr, "[%s] [%-5s] [%-9s] %.*s\n",
                     ts, lvl_str.c_str(), tag_str.c_str(),
                     static_cast<int>(message.size()), message.data());
    }
    std::fflush(stderr);
}

} // namespace aigirl
