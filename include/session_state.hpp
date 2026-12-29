// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <nlohmann/json.hpp>
#include "state.hpp"

namespace aigirl {

enum class SessionSource { UNKNOWN, CODEX_DESKTOP, CODEX_IDE, CODEX_CLI, ANTIGRAVITY_APP, ANTIGRAVITY_CLI, CLAUDE_CLI, DEEPSEEK_HARNESS };
enum class TaskState { OFFLINE, IDLE, THINKING, WORKING, TOOL_CALL, WAITING_APPROVAL,
                       COMPLETED, ERROR, INTERRUPTED, UNKNOWN };

std::string_view source_name(SessionSource source);
std::string_view task_state_name(TaskState state);
bool task_is_active(TaskState state);
std::string path_text(const std::filesystem::path& path);
std::filesystem::path utf8_path(std::string_view text);
double epoch_now();

struct RuntimeStatus {
    TaskState state;
    double observed_at;
};

struct SessionInfo {
    std::string id, model, effort, cwd, turn_id, mode;
    std::string last_event;
    std::string reason{"no_observation"};
    std::filesystem::path path;
    SessionSource source{SessionSource::UNKNOWN};
    TaskState state{TaskState::UNKNOWN};
    PetState sprite{PetState::IDLE};
    double last_event_time{}, turn_started_at{}, thanks_until{};
    std::uint64_t completion_serial{}, malformed_records{};
    bool child{}, helper{}, archived{}, has_rollout{};
};

enum class EventKind {
    METADATA, SETTINGS, CONTEXT, START, INPUT, THINK, WORK, TOOL_START, TOOL_END,
    COMPLETE, FAIL, INTERRUPT
};

struct SessionEvent {
    EventKind kind{EventKind::METADATA};
    std::string label, turn_id, root_turn_id, call_id, model, effort, cwd;
    PetState tool_sprite{PetState::WORKING};
    double timestamp{};
    bool thanks{}, approval{};
};

class StateEngine {
public:
    bool apply(SessionInfo& session, const SessionEvent& event, bool replay = false);

private:
    struct Tool {
        PetState sprite;
        bool approval;
    };

    std::unordered_map<std::string, Tool> pending_;
    TaskState phase_{TaskState::IDLE};
    bool terminal_{false};
    bool context_preferred_{false};
    bool observed_turn_{false};
    bool started_explicitly_{false};

    void project(SessionInfo& session, const SessionEvent& event);
};

nlohmann::json session_diagnostics(const SessionInfo& session);

} // namespace aigirl
