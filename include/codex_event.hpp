// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <optional>
#include "session_state.hpp"

namespace aigirl {

struct RolloutEvent {
    std::optional<SessionInfo> metadata;
    std::optional<SessionEvent> event;
    nlohmann::json limits;
    double limits_timestamp{};
};

double parse_iso_timestamp(std::string_view ts);
SessionSource codex_source(std::string originator, const nlohmann::json& source);
bool codex_child(const nlohmann::json& source);
bool codex_helper(std::string originator);
RolloutEvent parse_codex_record(const nlohmann::json& record);
std::optional<TaskState> parse_app_server_status(const nlohmann::json& status);
std::optional<SessionEvent> parse_app_server_event(const nlohmann::json& message);
nlohmann::json parse_codex_limits(const nlohmann::json& limits);
std::string json_string(const nlohmann::json& object, std::string_view key);

} // namespace aigirl
