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
#include <nlohmann/json.hpp>
#include "binding.hpp"
#include "session_state.hpp"

namespace aigirl {

class AntigravityMonitor {
public:
    explicit AntigravityMonitor(EnvKind kind);

    void poll(const std::string& workspace_hint = "", const std::string& window_title_hint = "");
    void set_home_dir(const std::string& custom_home);

    EnvKind kind() const { return kind_; }
    const std::string& raw_model() const { return raw_model_; }
    PetState activity() const { return activity_; }
    PetState display_activity() const;
    const std::string& session_path() const { return transcript_path_; }
    const std::string& conversation_id() const { return conversation_id_; }
    const std::string& home_dir() const { return home_dir_; }
    double last_event_time() const { return last_event_time_; }
    bool is_turn_active() const;
    SessionInfo session() const;

    static bool is_thanks_message(const std::string& text);
    static std::string extract_user_prompt(const std::string& raw);
    static PetState classify_tools(const std::vector<std::string>& tools);

    struct FileStamp {
        double mtime{0.0};
        std::uintmax_t size{0};
        bool exists{false};
        bool operator==(const FileStamp&) const = default;
    };

    struct DbStamp {
        FileStamp db;
        FileStamp wal;
        bool operator==(const DbStamp&) const = default;
    };

    struct SummaryRow {
        std::string conversation_id;
        std::string workspace_uris;
        std::string status;
        std::string source;
        std::string title;
        std::string preview;
        std::string parent_conversation_id;
        int nesting_depth{0};
    };

private:
    struct AnnotationCacheEntry {
        FileStamp stamp;
        double view_time{0.0};
    };

    EnvKind kind_;
    std::string home_dir_;
    std::string ide_log_dir_;
    std::string conversation_id_;
    std::string transcript_path_;
    std::uintmax_t transcript_offset_{0};
    bool transcript_loaded_{};
    bool transcript_has_model_{false};
    std::string last_window_title_hint_;
    double next_discovery_{0.0};
    double next_log_discovery_{0.0};
    double last_settings_mtime_{0.0};
    FileStamp last_settings_stamp_;
    FileStamp last_state_stamp_;
    bool state_initialized_{false};
    std::string last_state_placeholder_;
    std::unordered_map<std::string, std::string> placeholder_models_;
    std::unordered_map<std::string, DbStamp> scanned_placeholder_dbs_;
    bool placeholder_db_scanned_{false};
    double next_placeholder_scan_{0.0};

    std::unordered_map<std::string, SummaryRow> summaries_cache_;
    DbStamp summaries_stamp_;
    bool summaries_loaded_{false};
    std::unordered_map<std::string, AnnotationCacheEntry> annotation_cache_;
    std::string cached_step_conv_id_;
    DbStamp cached_step_db_stamp_;
    bool cached_step_running_{false};
    bool cached_step_valid_{false};

    std::string log_path_;
    std::uintmax_t log_offset_{0};
    double last_stream_time_{0.0};

    bool confirmation_pending_{false};
    int64_t confirmation_step_{-1};
    double confirmation_time_{0.0};

    std::string raw_model_;
    PetState activity_{PetState::IDLE};
    PetState recent_tool_activity_{PetState::THINKING};
    double recent_tool_until_{0.0};

    bool turn_active_{false};
    bool awaiting_final_response_{};
    bool turn_completed_{};
    std::uint64_t completion_serial_{};
    double completion_observed_at_{};
    bool has_pending_tools_{false};
    PetState pending_tools_state_{PetState::THINKING};
    double last_event_time_{0.0};
    double thanks_until_{0.0};
    int64_t last_thanks_step_{-1};

    void refresh_summaries(bool force = false);
    double read_annotation_view_time_cached(const std::string& cid);
    std::string find_latest_conversation(const std::string& workspace_hint,
                                         const std::string& window_title_hint,
                                         bool force_summaries = false);
    std::string find_latest_log() const;
    void read_settings();
    void read_app_state(double now, bool conversation_switched = false);
    void scan_placeholder_models(double now, bool force = false);
    std::string resolve_state_model(const std::string& raw, double now);
    void read_log(double now);
    void read_transcript(double now);
    void process_step(const nlohmann::json& step, bool replay, double now);
    std::string query_summary_status();
    bool has_running_db_step();
};

using AntigravityWatcher = AntigravityMonitor;

} // namespace aigirl
