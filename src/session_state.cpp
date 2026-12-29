// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "session_state.hpp"

#include <algorithm>
#include <chrono>

namespace aigirl {

std::string_view source_name(SessionSource source) {
    switch (source) {
        case SessionSource::CODEX_DESKTOP: return "codex-desktop";
        case SessionSource::CODEX_IDE: return "codex-ide";
        case SessionSource::CODEX_CLI: return "codex-cli";
        case SessionSource::ANTIGRAVITY_APP: return "antigravity-app";
        case SessionSource::ANTIGRAVITY_CLI: return "antigravity-cli";
        case SessionSource::CLAUDE_CLI: return "claude-cli";
        case SessionSource::DEEPSEEK_HARNESS: return "deepseek-harness";
        case SessionSource::UNKNOWN: return "unknown";
    }
    return "unknown";
}

std::string_view task_state_name(TaskState state) {
    switch (state) {
        case TaskState::OFFLINE: return "OFFLINE";
        case TaskState::IDLE: return "IDLE";
        case TaskState::THINKING: return "THINKING";
        case TaskState::WORKING: return "WORKING";
        case TaskState::TOOL_CALL: return "TOOL_CALL";
        case TaskState::WAITING_APPROVAL: return "WAITING_APPROVAL";
        case TaskState::COMPLETED: return "COMPLETED";
        case TaskState::ERROR: return "ERROR";
        case TaskState::INTERRUPTED: return "INTERRUPTED";
        case TaskState::UNKNOWN: return "UNKNOWN";
    }
    return "UNKNOWN";
}

bool task_is_active(TaskState state) {
    return state == TaskState::THINKING || state == TaskState::WORKING ||
           state == TaskState::TOOL_CALL || state == TaskState::WAITING_APPROVAL;
}

std::string path_text(const std::filesystem::path& path) {
    const auto utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
}

std::filesystem::path utf8_path(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

double epoch_now() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

bool StateEngine::apply(SessionInfo& session, const SessionEvent& event, bool replay) {
    if (!event.root_turn_id.empty() && event.turn_id != event.root_turn_id) return false;
    const bool other_turn = !event.turn_id.empty() && !session.turn_id.empty() &&
                            event.turn_id != session.turn_id;
    if (other_turn && event.kind != EventKind::START && event.kind != EventKind::CONTEXT) return false;

    switch (event.kind) {
        case EventKind::METADATA:
            if (session.state == TaskState::UNKNOWN && !observed_turn_) {
                session.state = TaskState::IDLE;
                session.reason = event.label;
            }
            break;
        case EventKind::CONTEXT:
        case EventKind::SETTINGS:
            if (event.kind == EventKind::SETTINGS && context_preferred_ && !terminal_) break;
            if (other_turn && !terminal_ && observed_turn_) return false;
            if (!event.model.empty() && event.model != session.model) session.effort.clear();
            if (!event.model.empty()) session.model = event.model;
            if (!event.effort.empty()) session.effort = event.effort;
            if (!event.cwd.empty()) session.cwd = event.cwd;
            // A context can precede task_started in older rollouts.
            context_preferred_ = event.kind == EventKind::CONTEXT;
            if (context_preferred_ && !observed_turn_ && !event.turn_id.empty()) session.turn_id = event.turn_id;
            break;
        case EventKind::START:
            if ((started_explicitly_ || terminal_) && !event.turn_id.empty() &&
                session.turn_id == event.turn_id) return false;
            if (other_turn || terminal_) context_preferred_ = false;
            if (!event.turn_id.empty()) session.turn_id = event.turn_id;
            session.turn_started_at = event.timestamp;
            session.thanks_until = 0;
            observed_turn_ = started_explicitly_ = true;
            terminal_ = false;
            pending_.clear();
            phase_ = TaskState::THINKING;
            break;
        case EventKind::INPUT:
            if (!observed_turn_) {
                observed_turn_ = true;
                session.turn_started_at = event.timestamp;
                phase_ = TaskState::THINKING;
            }
            if (!terminal_ && !replay && event.thanks && epoch_now() - event.timestamp < 30)
                session.thanks_until = epoch_now() + 1.3;
            break;
        case EventKind::THINK:
        case EventKind::WORK:
        case EventKind::TOOL_START:
        case EventKind::TOOL_END:
            if (terminal_ || (event.kind == EventKind::TOOL_START && event.call_id.empty())) return false;
            if (event.kind == EventKind::TOOL_END && !pending_.erase(event.call_id)) return false;
            if (!observed_turn_) session.turn_started_at = event.timestamp;
            observed_turn_ = true;
            if (!event.turn_id.empty()) session.turn_id = event.turn_id;
            if (event.kind == EventKind::TOOL_START)
                pending_[event.call_id] = {event.tool_sprite, event.approval};
            phase_ = event.kind == EventKind::WORK ? TaskState::WORKING : TaskState::THINKING;
            break;
        case EventKind::COMPLETE:
        case EventKind::FAIL:
        case EventKind::INTERRUPT: {
            const auto outcome = event.kind == EventKind::COMPLETE ? TaskState::COMPLETED :
                                 event.kind == EventKind::FAIL ? TaskState::ERROR : TaskState::INTERRUPTED;
            if (terminal_ && session.state == outcome) return false;
            if (terminal_ && outcome == TaskState::COMPLETED) return false;
            if (!event.turn_id.empty()) session.turn_id = event.turn_id;
            if (outcome == TaskState::COMPLETED && !replay && observed_turn_ && !terminal_)
                ++session.completion_serial;
            observed_turn_ = terminal_ = true;
            phase_ = outcome;
            pending_.clear();
            session.thanks_until = 0;
            break;
        }

    }

    session.last_event = event.label;
    session.last_event_time = std::max(session.last_event_time, event.timestamp);
    if (event.kind != EventKind::METADATA && event.kind != EventKind::CONTEXT && event.kind != EventKind::SETTINGS)
        project(session, event);
    return true;
}

void StateEngine::project(SessionInfo& session, const SessionEvent& event) {
    TaskState state = phase_;
    PetState sprite = PetState::IDLE;
    if (state == TaskState::THINKING) sprite = PetState::THINKING;
    if (state == TaskState::WORKING) sprite = PetState::WORKING;
    if (!pending_.empty()) {
        state = TaskState::TOOL_CALL;
        sprite = PetState::READING;
        for (const auto& [id, tool] : pending_) {
            if (tool.approval) {
                state = TaskState::WAITING_APPROVAL;
                sprite = PetState::NOTIFY;
                break;
            }
            if (tool.sprite == PetState::NOTIFY) sprite = PetState::NOTIFY;
            else if (tool.sprite != PetState::READING && sprite != PetState::NOTIFY) sprite = PetState::WORKING;
        }
    }
    if (session.state != state || session.sprite != sprite) session.reason = event.label;
    session.state = state;
    session.sprite = sprite;
}

nlohmann::json session_diagnostics(const SessionInfo& session) {
    nlohmann::json out = {
        {"id", session.id}, {"source", source_name(session.source)}, {"model", session.model},
        {"effort", session.effort}, {"journal", session.has_rollout ? path_text(session.path) : ""},
        {"state", task_state_name(session.state)}, {"reason", session.reason},
        {"last_event", session.last_event}, {"last_event_time", session.last_event_time},
        {"malformed_records", session.malformed_records}, {"background", session.child},
        {"archived", session.archived}, {"turn_id", session.turn_id}};
    if (!session.mode.empty()) out["mode"] = session.mode;
    return out;
}

} // namespace aigirl
