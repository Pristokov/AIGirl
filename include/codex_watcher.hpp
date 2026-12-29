// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <memory>
#include <optional>
#include "session_manager.hpp"

namespace aigirl {

// Two source adapters can share the same inventory and filesystem observer.
class CodexWatcher {
public:
    explicit CodexWatcher(CodexSessionFilter filter = CodexSessionFilter::ANY,
                          std::shared_ptr<SessionManager> manager = {});

    void poll(const std::string& workspace_hint = "");
    void set_manager(std::shared_ptr<SessionManager> manager);
    void select(std::shared_ptr<const SessionInventory> inventory, std::string_view workspace_hint,
                std::string_view pinned);
    const SessionInfo& session() const { return session_; }
    const std::string& raw_model() const { return session_.model; }
    PetState activity() const;
    PetState display_activity() const;
    std::string session_path() const { return session_.has_rollout ? path_text(session_.path) : ""; }
    const std::string& thread_id() const { return session_.id; }
    double last_event_time() const { return session_.last_event_time; }
    bool is_turn_active() const;

    nlohmann::json get_rate_limits() const;
    void update_account_limits(const nlohmann::json& limits);
    void update_runtime(std::string_view id, const std::optional<RuntimeStatus>& runtime);

private:
    CodexSessionFilter filter_;
    std::shared_ptr<SessionManager> manager_;
    std::shared_ptr<const SessionInventory> inventory_;
    SessionInfo session_;
    nlohmann::json account_limits_ = nlohmann::json::object();
};

class CodexDesktopMonitor : public CodexWatcher {
public:
    explicit CodexDesktopMonitor(const std::shared_ptr<SessionManager>& manager)
        : CodexWatcher(CodexSessionFilter::APP_ONLY, manager) {}
};

class CodexCLIMonitor : public CodexWatcher {
public:
    explicit CodexCLIMonitor(const std::shared_ptr<SessionManager>& manager)
        : CodexWatcher(CodexSessionFilter::CLI_ONLY, manager) {}
};

} // namespace aigirl
