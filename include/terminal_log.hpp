// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <string_view>

namespace aigirl {

enum class TerminalLogMode {
    AUTO = 0,
    ON = 1,
    OFF = -1,
};

// Configure whether detailed technical telemetry is streamed to stderr.
// AUTO enables output when stderr is attached to a TTY (unless AIGIRL_LOG=0).
void configure_terminal_log(TerminalLogMode mode);

// Fast lock-free check used to skip telemetry formatting when disabled.
bool terminal_log_enabled();

// Seconds elapsed since configure_terminal_log() was initialized.
double terminal_uptime_sec();

// Emit one structured, flushed line to stderr when terminal logging is enabled.
// Levels: "INFO", "EVENT", "STAT", "DEBUG", "WARN", "ERROR".
void terminal_log(std::string_view level, std::string_view tag, std::string_view message);

} // namespace aigirl
