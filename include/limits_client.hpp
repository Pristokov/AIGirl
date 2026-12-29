// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once
#include <optional>
#include <string>
#include <sys/types.h>
#include <nlohmann/json.hpp>

namespace aigirl {
// Nonblocking client of the installed Codex account API. No turns are started.
class LimitsClient {
public:
    explicit LimitsClient(std::string executable = "codex", double interval = 5.0);
    ~LimitsClient();
    LimitsClient(const LimitsClient&) = delete;
    LimitsClient& operator=(const LimitsClient&) = delete;
    std::optional<nlohmann::json> poll();
    void trigger_refresh();
    void stop();
    bool is_busy() const { return fd_ >= 0 || child_ > 0; }
    pid_t child_pid() const { return child_; }
    static std::string resolve_executable();
private:
    std::string executable_, input_, output_;
    double interval_, next_request_{0}, deadline_{0}, retry_at_{0}, kill_at_{0};
    int fd_{-1};
    pid_t child_{-1};
#ifdef _WIN32
    void* win_proc_{nullptr};
    void* win_job_{nullptr};
    void* win_in_write_{nullptr};
    void* win_out_read_{nullptr};
#endif
    bool auto_resolve_{false};
    bool initialized_{false}, pending_{false};
    bool start();
    void reap(double now);
    void queue(nlohmann::json message);
};

// Nonblocking client of the installed Antigravity CLI (`agy usage --output-format json`,
// falling back to `agy -p /usage --output-format json`).
class AntigravityLimitsClient {
public:
    explicit AntigravityLimitsClient(std::string executable = "", double interval = 30.0);
    ~AntigravityLimitsClient();
    AntigravityLimitsClient(const AntigravityLimitsClient&) = delete;
    AntigravityLimitsClient& operator=(const AntigravityLimitsClient&) = delete;

    std::optional<nlohmann::json> poll();
    void trigger_refresh();
    void stop();
    bool is_busy() const { return fd_ >= 0 || err_fd_ >= 0 || child_ > 0; }
    pid_t child_pid() const { return child_; }
    static std::string resolve_executable();

private:
    enum class StartResult { Started, Missing, Failed };
    std::string executable_, buffer_, err_buffer_;
    double interval_, next_request_{0}, deadline_{0}, retry_at_{0}, started_at_{0}, kill_at_{0};
    int fd_{-1}, err_fd_{-1};
    pid_t child_{-1};
#ifdef _WIN32
    void* win_proc_{nullptr};
    void* win_job_{nullptr};
    void* win_out_read_{nullptr};
    void* win_err_read_{nullptr};
#endif
    bool auto_resolve_{false};
    bool legacy_usage_{false};
    bool tried_legacy_fallback_{false};
    bool current_usage_ok_{false};
    bool term_sent_{false};
    StartResult start();
    void reap(double now);
};

} // namespace aigirl
