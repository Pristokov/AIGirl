// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <memory>
#include <vector>
#include "session_state.hpp"

namespace aigirl {

struct SessionInventory {
    std::vector<SessionInfo> sessions;
    nlohmann::json sources = nlohmann::json::array();
    nlohmann::json errors = nlohmann::json::array();
    nlohmann::json rate_limits = nlohmann::json::object();
    std::string active_desktop_session_id;
    std::string active_cli_session_id;
    std::string desktop_mode;
    bool ready{};
};

class SessionManager {
public:
    explicit SessionManager(bool background = false, std::filesystem::path home_override = {});
    ~SessionManager();
    SessionManager(const SessionManager&) = delete;
    SessionManager& operator=(const SessionManager&) = delete;

    std::shared_ptr<const SessionInventory> poll();
    void observe(std::vector<std::pair<std::string, SessionEvent>> events);
    void set_active(bool active);
    const std::filesystem::path& codex_home() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

enum class CodexSessionFilter { ANY, APP_ONLY, CLI_ONLY };

bool matches_codex_filter(const SessionInfo& session, CodexSessionFilter filter);
const SessionInfo* select_codex_session(const SessionInventory& inventory, CodexSessionFilter filter,
                                       std::string_view workspace = {}, std::string_view pinned = {},
                                       std::string_view previous = {});

} // namespace aigirl
