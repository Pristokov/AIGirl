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
#include <vector>
#include "session_state.hpp"

namespace aigirl {

class DeepSeekMonitor {
public:
    DeepSeekMonitor();

    void poll(const std::string& workspace_hint = "");
    void set_home_dir(const std::string& custom_home);

    const std::string& raw_model() const { return raw_model_; }
    PetState activity() const { return activity_; }
    PetState display_activity() const;
    const std::string& session_path() const { return session_path_; }
    const std::string& session_id() const { return session_id_; }
    const std::string& home_dir() const { return home_dir_; }
    double last_event_time() const { return last_event_time_; }
    bool is_turn_active() const { return turn_open_; }
    bool zstd_newer_than_cache() const { return zstd_newer_than_cache_; }
    SessionInfo session() const;
    nlohmann::json get_rate_limits() const;

    static std::string parse_default_model_yaml(const std::string& text);
    static bool zstd_available();
    static bool decompress_zstd_bytes(const char* src, size_t src_size, std::string& out);

    struct ParsedLogState {
        std::string session_id;
        std::string cwd;
        std::string model;
        double last_model_time{0.0};
        double last_event_time{0.0};
        bool turn_open{false};
        int pending_calls{0};
        bool active_question{false};
        std::int64_t last_turn{0};
        bool parsed_any{false};
    };
    static ParsedLogState parse_session_jsonl(const std::string& jsonl);

private:
    std::string home_dir_;
    std::string session_id_;
    std::string session_path_;
    std::string log_path_;
    std::string projcache_path_;
    std::string cwd_;
    std::string settings_model_;
    std::string raw_model_;
    PetState activity_{PetState::IDLE};
    bool turn_open_{false};
    bool has_pending_calls_{false};
    bool has_active_question_{false};
    bool has_retry_{false};
    bool turn_completed_{false};
    bool prev_turn_initialized_{false};
    std::int64_t last_turn_{0};
    std::uint64_t completion_serial_{0};
    double completion_observed_at_{0.0};
    double last_event_time_{0.0};
    double last_model_event_time_{0.0};
    double last_settings_mtime_{0.0};
    std::uintmax_t last_settings_size_{0};
    double last_cache_mtime_{0.0};
    std::uintmax_t last_cache_size_{0};
    double last_log_mtime_{0.0};
    std::uintmax_t last_log_size_{0};
    double next_discovery_{0.0};
    double next_settings_dir_scan_{0.0};
    bool zstd_newer_than_cache_{false};
    bool parsed_from_log_{false};

    struct SettingsFileCache {
        double mtime{0.0};
        std::uintmax_t size{0};
        std::string model;
    };
    struct ProjCacheMeta {
        double mtime{0.0};
        std::uintmax_t size{0};
        std::string cwd;
        bool active{false};
    };
    std::vector<std::string> settings_candidates_;
    std::unordered_map<std::string, SettingsFileCache> settings_file_cache_;
    std::unordered_map<std::string, ProjCacheMeta> projcache_meta_cache_;

    void reset_session_state();
    void read_settings(double now);
    void discover_session(const std::string& workspace_hint);
    bool read_session_log(double now);
    void read_projcache(double now);
    void apply_activity_state(bool open_turn, std::int64_t turn_num,
                              bool pending_calls, bool active_question,
                              bool retry, double event_time, double now);
};

} // namespace aigirl
