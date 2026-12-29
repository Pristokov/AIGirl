// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "session_state.hpp"

namespace aigirl {

class ClaudeMonitor {
public:
    ClaudeMonitor();

    void poll(const std::string& workspace_hint = "");
    void set_home_dir(const std::string& custom_home);
    void refresh_limits();

    const std::string& raw_model() const { return raw_model_; }
    PetState activity() const { return activity_; }
    PetState display_activity() const;
    const std::string& session_path() const { return transcript_path_; }
    const std::string& session_id() const { return session_id_; }
    const std::string& home_dir() const { return home_dir_; }
    double last_event_time() const { return last_event_time_; }
    bool is_turn_active() const;
    SessionInfo session() const;
    nlohmann::json get_rate_limits() const;

    static bool is_thanks_message(const std::string& text);
    static PetState classify_tools(const std::vector<std::string>& tools);
    static std::string limits_cache_path(const std::string& home_dir);
    static nlohmann::json parse_rate_limits_json(const nlohmann::json& payload, double now_epoch);
    static bool is_limits_hook_installed(const std::string& home_dir);
    static bool install_limits_hook(const std::string& home_dir, std::string& error_out);
    static bool remove_limits_hook(const std::string& home_dir, std::string& error_out);

private:
    std::string home_dir_;
    std::string transcript_path_;
    std::string session_id_;
    std::string cwd_;
    std::string effort_;
    std::string settings_model_;
    std::uintmax_t transcript_offset_{0};
    bool transcript_loaded_{false};
    bool transcript_has_model_{false};
    double next_discovery_{0.0};
    double last_settings_mtime_{0.0};
    std::uintmax_t last_settings_size_{0};
    double last_hook_settings_mtime_{-1.0};
    std::uintmax_t last_hook_settings_size_{0};
    bool hook_checked_{false};

    std::string raw_model_;
    PetState activity_{PetState::IDLE};
    PetState recent_tool_activity_{PetState::THINKING};
    double recent_tool_until_{0.0};

    bool turn_active_{false};
    bool awaiting_final_response_{false};
    bool turn_completed_{false};
    bool turn_error_{false};
    bool turn_interrupted_{false};
    std::uint64_t completion_serial_{0};
    double completion_observed_at_{0.0};
    bool has_pending_tools_{false};
    bool waiting_approval_{false};
    PetState pending_tools_state_{PetState::THINKING};
    std::unordered_set<std::string> pending_tool_ids_;
    double last_event_time_{0.0};
    double thanks_until_{0.0};
    std::string last_thanks_uuid_;

    nlohmann::json cached_limits_{nlohmann::json::object()};
    double last_limits_mtime_{0.0};
    std::uintmax_t last_limits_size_{0};
    std::string last_limits_path_;
    double next_local_usage_scan_{0.0};
    std::uint64_t five_hour_messages_{0};
    std::uint64_t five_hour_tokens_{0};
    std::uint64_t seven_day_messages_{0};
    std::uint64_t seven_day_tokens_{0};
    double local_session_cost_usd_{-1.0};
    bool hook_installed_{false};
    double next_hook_check_{0.0};

    struct CachedUsageSample {
        double ts{0.0};
        std::uint64_t tokens{0};
        std::string msg_id;
    };
    struct CachedUsageFile {
        double mtime{0.0};
        std::uintmax_t size{0};
        double last_cost{-1.0};
        std::vector<CachedUsageSample> samples;
    };
    struct CachedLiveSessionFile {
        double mtime{0.0};
        std::uintmax_t size{0};
        std::string sid;
        std::string cwd;
        int64_t pid{-1};
    };
    struct CachedSessionCwd {
        double mtime{0.0};
        std::uintmax_t size{0};
        std::string cwd;
    };
    std::unordered_map<std::string, CachedUsageFile> usage_file_cache_;
    std::unordered_map<std::string, CachedLiveSessionFile> live_session_cache_;
    std::unordered_map<std::string, CachedSessionCwd> session_cwd_cache_;

    void reset_session_state();
    void read_settings();
    void read_rate_limits(double now);
    void read_local_usage_summary(double now);
    std::string find_latest_session(const std::string& workspace_hint);
    void read_transcript(double now);
    void process_record(const nlohmann::json& record, bool replay, double now);
};

} // namespace aigirl
