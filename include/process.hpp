// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <sys/types.h>
#include "binding.hpp"

namespace aigirl {

struct ProcessSnapshot {
    bool antigravity_app{false};
    bool antigravity_cli{false};
    bool codex_app{false};
    bool codex_cli{false};
    bool claude_cli{false};
    bool deepseek_harness{false};

    bool has_any() const {
        return antigravity_app || antigravity_cli || codex_app || codex_cli || claude_cli || deepseek_harness;
    }

    bool has_env(EnvKind env) const {
        switch (env) {
            case EnvKind::ANTIGRAVITY_APP: return antigravity_app;
            case EnvKind::ANTIGRAVITY_CLI: return antigravity_cli;
            case EnvKind::CODEX_APP: return codex_app;
            case EnvKind::CODEX_CLI: return codex_cli;
            case EnvKind::CLAUDE_CLI: return claude_cli;
            case EnvKind::DEEPSEEK_HARNESS: return deepseek_harness;
        }
        return false;
    }
};

ProcessSnapshot detect_processes(const std::filesystem::path& proc_root = "/proc", pid_t ignore_pid = -1);
void start_async_process_monitor(pid_t ignore_pid = -1);
void stop_async_process_monitor();
ProcessSnapshot detect_processes_fast(pid_t ignore_pid = -1);
std::optional<EnvKind> detect_terminal_ai_env(pid_t root_pid, const std::filesystem::path& proc_root = "/proc",
                                              pid_t ignore_pid = -1);
std::optional<EnvKind> detect_detached_terminal_ai_env(const std::string& wm_class, const std::string& title,
                                                       const std::filesystem::path& proc_root = "/proc",
                                                       pid_t ignore_pid = -1);
std::optional<std::string> get_process_cwd(pid_t pid, const std::filesystem::path& proc_root = "/proc");
std::optional<std::string> get_ai_cli_cwd(EnvKind env, const std::filesystem::path& proc_root = "/proc",
                                          pid_t ignore_pid = -1);
bool is_pid_alive(pid_t pid, const std::filesystem::path& proc_root = "/proc");
bool is_window_class_running(const std::string& wm_class, const std::filesystem::path& proc_root = "/proc");

} // namespace aigirl
