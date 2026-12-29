// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "codex_watcher.hpp"
#include "codex_event.hpp"

#include <algorithm>

namespace aigirl {

CodexWatcher::CodexWatcher(CodexSessionFilter filter, std::shared_ptr<SessionManager> manager)
    : filter_(filter), manager_(manager ? std::move(manager) : std::make_shared<SessionManager>()) {}

void CodexWatcher::poll(const std::string& workspace_hint) {
    select(manager_->poll(), workspace_hint, {});
}

void CodexWatcher::set_manager(std::shared_ptr<SessionManager> manager) {
    manager_ = manager ? std::move(manager) : std::make_shared<SessionManager>();
    inventory_.reset();
    session_ = {};
}

void CodexWatcher::select(std::shared_ptr<const SessionInventory> inventory, std::string_view workspace,
                          std::string_view pinned) {
    inventory_ = std::move(inventory);
    if (const auto* selected = select_codex_session(*inventory_, filter_, workspace, pinned, session_.id)) {
        session_ = *selected;
    } else {
        session_ = {};
        session_.state = inventory_->ready ? TaskState::OFFLINE : TaskState::UNKNOWN;
        session_.reason = inventory_->ready ? "no_eligible_session" : "discovery_in_progress";
    }
}

namespace {

constexpr double kCodexActiveStaleSec = 300.0;

bool session_is_stale_active(const SessionInfo& s) {
    if (!task_is_active(s.state)) return false;
    const double ref_ts = std::max(s.last_event_time, s.turn_started_at);
    return ref_ts > 0.0 && (epoch_now() - ref_ts) > kCodexActiveStaleSec;
}

} // namespace

PetState CodexWatcher::activity() const {
    if (session_is_stale_active(session_)) return PetState::IDLE;
    return session_.sprite;
}

bool CodexWatcher::is_turn_active() const {
    return task_is_active(session_.state) && !session_is_stale_active(session_);
}

PetState CodexWatcher::display_activity() const {
    if (session_.thanks_until > epoch_now() && session_.state != TaskState::WAITING_APPROVAL)
        return PetState::PETTED;
    return activity();
}

nlohmann::json CodexWatcher::get_rate_limits() const {
    nlohmann::json data = inventory_ ? inventory_->rate_limits : nlohmann::json::object();
    if (account_limits_.value("updated_at", 0.0) > data.value("updated_at", 0.0)) data = account_limits_;
    if (!data.contains("updated_at")) data["updated_at"] = 0.0;
    for (const auto* key : {"primary", "secondary"}) {
        if (!data.contains(key)) continue;
        const auto reset = data[key].value("resets_at", 0LL);
        if (reset > 0 && epoch_now() >= reset) data[key]["remaining_percent"] = nullptr;
    }
    return data;
}

void CodexWatcher::update_account_limits(const nlohmann::json& limits) {
    if (!limits.is_object()) return;
    nlohmann::json limit_id = limits.contains("limitId") ? limits["limitId"]
                            : limits.contains("limit_id") ? limits["limit_id"]
                            : nlohmann::json();
    nlohmann::json normalized = {{"limit_id", std::move(limit_id)}};
    for (const auto* key : {"primary", "secondary"}) {
        const auto window = limits.value(key, nlohmann::json());
        if (!window.is_object()) continue;
        const auto used = window.contains("usedPercent") ? window["usedPercent"]
                        : window.contains("used_percent") ? window["used_percent"]
                        : nlohmann::json();
        const auto mins = window.contains("windowDurationMins") ? window["windowDurationMins"]
                        : window.contains("window_minutes") ? window["window_minutes"]
                        : nlohmann::json();
        const auto reset = window.contains("resetsAt") ? window["resetsAt"]
                         : window.contains("resets_at") ? window["resets_at"]
                         : nlohmann::json();
        normalized[key] = {{"used_percent", used},
                           {"window_minutes", mins},
                           {"resets_at", reset}};
    }
    auto parsed = parse_codex_limits(normalized);
    if (!parsed.empty()) {
        account_limits_ = std::move(parsed);
        account_limits_["updated_at"] = epoch_now();
    }
}

void CodexWatcher::update_runtime(std::string_view id, const std::optional<RuntimeStatus>& runtime) {
    if (id.empty() || session_.id != id || !runtime || runtime->observed_at < session_.last_event_time) return;
    if (runtime->state == TaskState::WORKING && task_is_active(session_.state)) return;
    if (runtime->state == TaskState::IDLE) {
        if (task_is_active(session_.state)) {
            // An idle thread proves activity ended. Only a turn event identifies the outcome.
            session_.state = TaskState::UNKNOWN;
        } else if (session_.state == TaskState::UNKNOWN) {
            session_.state = TaskState::IDLE;
        } else {
            return;
        }
    } else {
        session_.state = runtime->state;
    }
    session_.sprite = session_.state == TaskState::WAITING_APPROVAL ? PetState::NOTIFY :
                      session_.state == TaskState::WORKING ? PetState::WORKING : PetState::IDLE;
    session_.last_event_time = std::max(session_.last_event_time, runtime->observed_at);
    session_.last_event = session_.reason = "app_server.thread_status";
}

} // namespace aigirl
