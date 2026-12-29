// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "antigravity_watcher.hpp"
#include "platform.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <regex>
#include <sstream>
#include <sqlite3.h>

namespace aigirl {
namespace {

namespace fs = std::filesystem;

double now_sec() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string to_lower_utf8(const std::string& str) {
    std::string result;
    result.reserve(str.size());
    for (size_t i = 0; i < str.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(str[i]);
        if (c >= 'A' && c <= 'Z') {
            result += static_cast<char>(c + 32);
        } else if (c == 0xD0 && i + 1 < str.size()) {
            unsigned char c2 = static_cast<unsigned char>(str[i + 1]);
            if (c2 >= 0x90 && c2 <= 0x9F) {
                result += static_cast<char>(0xD0);
                result += static_cast<char>(c2 + 0x20);
                ++i;
            } else if (c2 >= 0xA0 && c2 <= 0xAF) {
                result += static_cast<char>(0xD1);
                result += static_cast<char>(c2 - 0x20);
                ++i;
            } else if (c2 == 0x81) {
                result += static_cast<char>(0xD1);
                result += static_cast<char>(0x91);
                ++i;
            } else {
                result += static_cast<char>(c);
            }
        } else {
            result += static_cast<char>(c);
        }
    }
    return result;
}

double parse_iso_time(const std::string& ts) {
    if (ts.size() < 19) return 0.0;
    auto parse_digits = [&](size_t pos, size_t len, int& out) -> bool {
        if (pos + len > ts.size()) return false;
        int v = 0;
        for (size_t i = 0; i < len; ++i) {
            const unsigned char c = static_cast<unsigned char>(ts[pos + i]);
            if (c < '0' || c > '9') return false;
            v = v * 10 + (c - '0');
        }
        out = v;
        return true;
    };
    if (ts[4] != '-' || ts[7] != '-' || (ts[10] != 'T' && ts[10] != 't' && ts[10] != ' ') ||
        ts[13] != ':' || ts[16] != ':') {
        return 0.0;
    }
    int year = 0, mon = 0, day = 0, hour = 0, min = 0, sec = 0;
    if (!parse_digits(0, 4, year) || !parse_digits(5, 2, mon) || !parse_digits(8, 2, day) ||
        !parse_digits(11, 2, hour) || !parse_digits(14, 2, min) || !parse_digits(17, 2, sec)) {
        return 0.0;
    }
    if (year < 1970 || mon < 1 || mon > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || min < 0 || min > 59 || sec < 0 || sec > 60) {
        return 0.0;
    }
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = mon - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = min;
    tm.tm_sec = sec;
    const time_t base = utc_timegm(&tm);
    if (base <= 0) return 0.0;

    size_t pos = 19;
    double frac = 0.0;
    if (pos < ts.size() && (ts[pos] == '.' || ts[pos] == ',')) {
        ++pos;
        double place = 0.1;
        while (pos < ts.size() && std::isdigit(static_cast<unsigned char>(ts[pos]))) {
            frac += (ts[pos] - '0') * place;
            place *= 0.1;
            ++pos;
        }
    }
    int tz_offset_sec = 0;
    if (pos < ts.size() && (ts[pos] == '+' || ts[pos] == '-')) {
        const int sign = ts[pos] == '+' ? 1 : -1;
        ++pos;
        int tz_h = 0, tz_m = 0;
        if (parse_digits(pos, 2, tz_h)) {
            pos += 2;
            if (pos < ts.size() && ts[pos] == ':') ++pos;
            if (pos + 2 <= ts.size()) parse_digits(pos, 2, tz_m);
            tz_offset_sec = sign * (tz_h * 3600 + tz_m * 60);
        }
    }
    return static_cast<double>(base - tz_offset_sec) + frac;
}

std::string json_str(const nlohmann::json& obj, const char* key) {
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_string()) ? it->get<std::string>() : std::string{};
}

int64_t json_i64(const nlohmann::json& obj, const char* key, int64_t fallback = -1) {
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_number_integer()) ? it->get<int64_t>() : fallback;
}

std::string percent_decode(const std::string& s) {
    auto hex_val = [](unsigned char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = hex_val(static_cast<unsigned char>(s[i + 1]));
            const int lo = hex_val(static_cast<unsigned char>(s[i + 2]));
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

double file_mtime_sec(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) return 0.0;
    auto modified = fs::last_write_time(path, ec);
    if (ec) return 0.0;
    return std::chrono::duration<double>(
        fs::file_time_type::clock::to_sys(modified).time_since_epoch()).count();
}

std::tuple<double, std::uintmax_t, bool> file_stat_info(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return {0.0, 0, false};
    auto modified = fs::last_write_time(path, ec);
    if (ec) return {0.0, 0, false};
    const double mt = std::chrono::duration<double>(
        fs::file_time_type::clock::to_sys(modified).time_since_epoch()).count();
    const auto sz = fs::file_size(path, ec);
    return {mt, ec ? 0 : sz, true};
}

std::string normalize_workspace_path(std::string p) {
    if (p.starts_with("file://")) {
        p.erase(0, 7);
        p = percent_decode(p);
    }
#ifdef _WIN32
    if (p.size() >= 3 && p[0] == '/' && std::isalpha(static_cast<unsigned char>(p[1])) && p[2] == ':') {
        p.erase(0, 1);
    }
    std::replace(p.begin(), p.end(), '\\', '/');
    p = lower_ascii(std::move(p));
#endif
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    return p;
}

bool workspace_matches(const std::string& workspace_uris_json, const std::string& hint) {
    if (hint.empty() || workspace_uris_json.empty()) return false;
    const auto norm_hint = normalize_workspace_path(hint);
    if (norm_hint.empty()) return false;
    auto parsed = nlohmann::json::parse(workspace_uris_json, nullptr, false);
    if (parsed.is_array()) {
        for (const auto& item : parsed) {
            if (!item.is_string()) continue;
            const auto uri = normalize_workspace_path(item.get<std::string>());
            if (uri == norm_hint ||
                norm_hint.starts_with(uri + "/") ||
                uri.starts_with(norm_hint + "/")) {
                return true;
            }
        }
        return false;
    }
    return workspace_uris_json.find(norm_hint) != std::string::npos;
}

using SummaryRow = AntigravityMonitor::SummaryRow;

AntigravityMonitor::FileStamp make_file_stamp(const fs::path& path) {
    const auto [mt, sz, ex] = file_stat_info(path);
    return {mt, sz, ex};
}

AntigravityMonitor::DbStamp make_db_stamp(const fs::path& db_path) {
    fs::path wal_path = db_path;
    wal_path += "-wal";
    return {make_file_stamp(db_path), make_file_stamp(wal_path)};
}

std::string trim_and_collapse_ws(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    bool in_ws = true;
    for (unsigned char c : in) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!in_ws) {
                out.push_back(' ');
                in_ws = true;
            }
        } else {
            out.push_back(static_cast<char>(c));
            in_ws = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool window_title_matches_summary(const std::string& raw_win_title, const SummaryRow& row) {
    std::string needle = trim_and_collapse_ws(raw_win_title);
    if (needle.empty()) return false;
    for (const std::string_view suffix : {" - Antigravity", " — Antigravity", " – Antigravity"}) {
        if (needle.size() > suffix.size() &&
            needle.compare(needle.size() - suffix.size(), suffix.size(), suffix) == 0) {
            needle.erase(needle.size() - suffix.size());
            needle = trim_and_collapse_ws(needle);
            break;
        }
    }
    if (needle.empty() || lower_ascii(needle) == "antigravity") return false;

    if (needle.size() >= 3 && needle.ends_with("...")) {
        needle.erase(needle.size() - 3);
    } else if (needle.size() >= 3 && needle.ends_with("\xE2\x80\xA6")) { // UTF-8 ellipsis '…'
        needle.erase(needle.size() - 3);
    }
    needle = trim_and_collapse_ws(needle);
    if (needle.size() < 4) return false;

    const std::string needle_l = to_lower_utf8(needle);
    auto match_field = [&](const std::string& raw_field, const std::string& query_l, bool allow_prefix) {
        const std::string field = trim_and_collapse_ws(raw_field);
        if (field.empty()) return false;
        const std::string field_l = to_lower_utf8(field);
        if (allow_prefix) return field_l.starts_with(query_l);
        return field_l == query_l;
    };
    if (match_field(row.title, needle_l, true) || match_field(row.preview, needle_l, true)) {
        return true;
    }

    // Antigravity also formats window titles as "<Conversation Title> - <Workspace>"
    // (sometimes truncated to "... - AI..."). Try matching the title before the last separator.
    size_t sep_pos = std::string::npos;
    for (const std::string_view sep : {" - ", " \xE2\x80\x94 ", " \xE2\x80\x93 "}) {
        const size_t pos = needle.rfind(sep);
        if (pos != std::string::npos && (sep_pos == std::string::npos || pos > sep_pos)) {
            sep_pos = pos;
        }
    }
    if (sep_pos != std::string::npos) {
        const std::string base = trim_and_collapse_ws(needle.substr(0, sep_pos));
        if (base.size() >= 4) {
            const std::string base_l = to_lower_utf8(base);
            if (match_field(row.title, base_l, false) || match_field(row.preview, base_l, false)) {
                return true;
            }
        }
    }
    return false;
}

double read_annotation_view_time(const fs::path& home, const std::string& cid) {
    const fs::path ann = home / "annotations" / (cid + ".pbtxt");
    std::error_code ec;
    if (!fs::is_regular_file(ann, ec)) return 0.0;
    std::ifstream in(ann);
    if (in) {
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto pos = content.find("last_user_view_time");
        if (pos != std::string::npos) {
            const auto sec_pos = content.find("seconds:", pos);
            if (sec_pos != std::string::npos) {
                size_t i = sec_pos + 8;
                while (i < content.size() && std::isspace(static_cast<unsigned char>(content[i]))) ++i;
                long long secs = 0;
                bool has_sec = false;
                while (i < content.size() && std::isdigit(static_cast<unsigned char>(content[i]))) {
                    secs = secs * 10 + (content[i] - '0');
                    has_sec = true;
                    ++i;
                }
                if (has_sec && secs > 0) {
                    double frac = 0.0;
                    const auto brace_end = content.find('}', sec_pos);
                    const auto nano_pos = content.find("nanos:", i);
                    if (nano_pos != std::string::npos && (brace_end == std::string::npos || nano_pos < brace_end)) {
                        size_t j = nano_pos + 6;
                        while (j < content.size() && std::isspace(static_cast<unsigned char>(content[j]))) ++j;
                        long long nanos = 0;
                        while (j < content.size() && std::isdigit(static_cast<unsigned char>(content[j]))) {
                            nanos = nanos * 10 + (content[j] - '0');
                            ++j;
                        }
                        frac = static_cast<double>(nanos) * 1e-9;
                    }
                    return static_cast<double>(secs) + frac;
                }
            }
        }
    }
    return file_mtime_sec(ann);
}

std::unordered_map<std::string, SummaryRow> load_summaries(const fs::path& home) {
    std::unordered_map<std::string, SummaryRow> out;
    const auto db_path = home / "conversation_summaries.db";
    std::error_code ec;
    if (!fs::is_regular_file(db_path, ec)) return out;
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(path_utf8(db_path).c_str(), &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return out;
    }
    sqlite3_busy_timeout(db, 100);
    bool has_title = false;
    bool has_preview = false;
    bool has_parent = false;
    bool has_nesting = false;
    {
        sqlite3_stmt* pragma = nullptr;
        if (sqlite3_prepare_v2(db, "PRAGMA table_info(conversation_summaries)", -1, &pragma, nullptr) == SQLITE_OK) {
            while (sqlite3_step(pragma) == SQLITE_ROW) {
                const auto* col = sqlite3_column_text(pragma, 1);
                if (!col) continue;
                const std::string name(reinterpret_cast<const char*>(col));
                if (name == "title") has_title = true;
                else if (name == "preview") has_preview = true;
                else if (name == "parent_conversation_id") has_parent = true;
                else if (name == "nesting_depth") has_nesting = true;
            }
        }
        if (pragma) sqlite3_finalize(pragma);
    }
    sqlite3_stmt* stmt = nullptr;
    const std::string sql = std::string("SELECT conversation_id, workspace_uris, status, source, ") +
        (has_title ? "title" : "''") + ", " +
        (has_preview ? "preview" : "''") + ", " +
        (has_parent ? "parent_conversation_id" : "''") + ", " +
        (has_nesting ? "nesting_depth" : "0") +
        " FROM conversation_summaries";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const auto* cid = sqlite3_column_text(stmt, 0);
            if (!cid) continue;
            const auto* uris = sqlite3_column_text(stmt, 1);
            const auto* st = sqlite3_column_text(stmt, 2);
            const auto* src = sqlite3_column_text(stmt, 3);
            const auto* title = sqlite3_column_text(stmt, 4);
            const auto* preview = sqlite3_column_text(stmt, 5);
            const auto* parent = sqlite3_column_text(stmt, 6);
            const int nesting = sqlite3_column_int(stmt, 7);
            SummaryRow row{
                reinterpret_cast<const char*>(cid),
                uris ? reinterpret_cast<const char*>(uris) : "",
                st ? reinterpret_cast<const char*>(st) : "",
                src ? reinterpret_cast<const char*>(src) : "",
                title ? reinterpret_cast<const char*>(title) : "",
                preview ? reinterpret_cast<const char*>(preview) : "",
                parent ? reinterpret_cast<const char*>(parent) : "",
                nesting
            };
            out[row.conversation_id] = std::move(row);
        }
    }
    if (stmt) sqlite3_finalize(stmt);
    sqlite3_close(db);
    return out;
}

} // namespace

AntigravityMonitor::AntigravityMonitor(EnvKind kind) : kind_(kind) {
    const std::string home_str = user_home_dir();
    if (kind_ == EnvKind::ANTIGRAVITY_APP) {
        const char* override_home = std::getenv("AIGIRL_AGY_APP_HOME");
        home_dir_ = (override_home && *override_home) ? override_home : (home_str + "/.gemini/antigravity");
        const char* override_logs = std::getenv("AIGIRL_AGY_IDE_LOGS");
        if (override_logs && *override_logs) {
            ide_log_dir_ = override_logs;
        } else {
#ifdef _WIN32
            const char* appdata = std::getenv("APPDATA");
            ide_log_dir_ = (appdata && *appdata)
                ? (std::string(appdata) + "/Antigravity/logs")
                : (home_str + "/AppData/Roaming/Antigravity/logs");
#elif defined(__APPLE__)
            // Electron/VS Code-based apps on macOS store logs under Application Support/<App>/logs
            // or ~/Library/Logs/<App>. Check both, falling back to Application Support.
            std::error_code log_ec;
            const std::string app_sup_logs = home_str + "/Library/Application Support/Antigravity/logs";
            const std::string lib_logs = home_str + "/Library/Logs/Antigravity";
            const std::string xdg_logs = home_str + "/.config/Antigravity/logs";
            if (fs::is_directory(app_sup_logs, log_ec)) ide_log_dir_ = app_sup_logs;
            else if (fs::is_directory(lib_logs, log_ec)) ide_log_dir_ = lib_logs;
            else if (fs::is_directory(xdg_logs, log_ec)) ide_log_dir_ = xdg_logs;
            else ide_log_dir_ = app_sup_logs;
#else
            ide_log_dir_ = home_str + "/.config/Antigravity/logs";
#endif
        }
        raw_model_ = "gemini-4-hydrogen-xhigh";
        placeholder_models_ = {
            {"MODEL_PLACEHOLDER_M400", "claude-opus-5-5-low"},
            {"MODEL_PLACEHOLDER_M401", "claude-opus-5-5-medium"},
            {"MODEL_PLACEHOLDER_M402", "claude-opus-5-5-high"},
            {"MODEL_PLACEHOLDER_M403", "claude-sonnet-5-5-low"},
            {"MODEL_PLACEHOLDER_M404", "claude-sonnet-5-5-medium"},
            {"MODEL_PLACEHOLDER_M405", "claude-sonnet-5-5-high"},
            {"MODEL_PLACEHOLDER_M427", "gemini-4-carbon-high"},
            {"MODEL_PLACEHOLDER_M437", "gemini-4-carbon-medium"},
            {"MODEL_PLACEHOLDER_M438", "gemini-4-carbon-low"},
            {"MODEL_PLACEHOLDER_M525", "gemini-4-hydrogen-high"},
            {"MODEL_PLACEHOLDER_M526", "gemini-4-hydrogen-medium"},
            {"MODEL_PLACEHOLDER_M527", "gemini-4-hydrogen-low"},
            {"MODEL_PLACEHOLDER_M528", "gemini-4-hydrogen-xhigh"},
            {"MODEL_PLACEHOLDER_M532", "gemini-4-neon-high"},
            {"MODEL_PLACEHOLDER_M533", "gemini-4-neon-medium"},
            {"MODEL_PLACEHOLDER_M534", "gemini-4-neon-low"},
            {"MODEL_PLACEHOLDER_M535", "gemini-4-neon-xhigh"},
            {"MODEL_PLACEHOLDER_M556", "gemini-4-helium-high"},
            {"MODEL_PLACEHOLDER_M557", "gemini-4-helium-medium"},
            {"MODEL_PLACEHOLDER_M558", "gemini-4-helium-low"},
            {"MODEL_PLACEHOLDER_M559", "gemini-4-helium-xhigh"},
        };
    } else {
        const char* override_home = std::getenv("AIGIRL_AGY_CLI_HOME");
        home_dir_ = (override_home && *override_home) ? override_home : (home_str + "/.gemini/antigravity-cli");
        raw_model_ = "Gemini 4 Hydrogen (High)";
    }
}

void AntigravityMonitor::set_home_dir(const std::string& custom_home) {
    const std::string home_str = user_home_dir();
    std::string next = custom_home;
    while (next.size() > 1 && (next.back() == '/' || next.back() == '\\')) next.pop_back();
    if (next.empty()) {
        if (kind_ == EnvKind::ANTIGRAVITY_APP) {
            const char* override_home = std::getenv("AIGIRL_AGY_APP_HOME");
            next = (override_home && *override_home) ? override_home : (home_str + "/.gemini/antigravity");
        } else {
            const char* override_home = std::getenv("AIGIRL_AGY_CLI_HOME");
            next = (override_home && *override_home) ? override_home : (home_str + "/.gemini/antigravity-cli");
        }
    }
    if (next == home_dir_) return;
    home_dir_ = std::move(next);
    conversation_id_.clear();
    transcript_path_.clear();
    transcript_offset_ = 0;
    transcript_loaded_ = false;
    transcript_has_model_ = false;
    last_window_title_hint_.clear();
    next_discovery_ = 0.0;
    next_log_discovery_ = 0.0;
    last_settings_mtime_ = 0.0;
    last_settings_stamp_ = {};
    last_state_stamp_ = {};
    state_initialized_ = false;
    last_state_placeholder_.clear();
    scanned_placeholder_dbs_.clear();
    placeholder_db_scanned_ = false;
    next_placeholder_scan_ = 0.0;
    summaries_cache_.clear();
    summaries_stamp_ = {};
    summaries_loaded_ = false;
    annotation_cache_.clear();
    cached_step_conv_id_.clear();
    cached_step_db_stamp_ = {};
    cached_step_running_ = false;
    cached_step_valid_ = false;
    log_path_.clear();
    log_offset_ = 0;
    last_stream_time_ = 0.0;
    confirmation_pending_ = false;
    confirmation_step_ = -1;
    confirmation_time_ = 0.0;
    raw_model_ = (kind_ == EnvKind::ANTIGRAVITY_APP) ? "gemini-4-hydrogen-xhigh" : "Gemini 4 Hydrogen (High)";
    activity_ = PetState::IDLE;
    recent_tool_activity_ = PetState::THINKING;
    recent_tool_until_ = 0.0;
    turn_active_ = false;
    awaiting_final_response_ = false;
    turn_completed_ = false;
    has_pending_tools_ = false;
    pending_tools_state_ = PetState::THINKING;
    last_event_time_ = 0.0;
    thanks_until_ = 0.0;
    last_thanks_step_ = -1;
}

std::string AntigravityMonitor::extract_user_prompt(const std::string& raw) {
    if (raw.empty()) return "";
    const std::string tag_open = "<USER_REQUEST>";
    const std::string tag_close = "</USER_REQUEST>";
    auto pos_open = raw.find(tag_open);
    if (pos_open != std::string::npos) {
        auto pos_close = raw.find(tag_close, pos_open + tag_open.size());
        if (pos_close != std::string::npos) {
            std::string content = raw.substr(pos_open + tag_open.size(), pos_close - (pos_open + tag_open.size()));
            size_t start = content.find_first_not_of(" \t\n\r");
            size_t end = content.find_last_not_of(" \t\n\r");
            if (start != std::string::npos && end != std::string::npos) {
                return content.substr(start, end - start + 1);
            }
            return content;
        }
    }
    return raw;
}

bool AntigravityMonitor::is_thanks_message(const std::string& text) {
    if (text.empty()) return false;
    std::string lower = to_lower_utf8(text);
    static const std::vector<std::string> thanks_keywords = {
        "спасибо", "пасиб", "пасибо", "сяп", "благодар", "от души",
        "thank you", "thanks", "thx", "tysm", "дякую"
    };
    for (const auto& kw : thanks_keywords) {
        if (lower.find(kw) != std::string::npos) return true;
    }
    return false;
}

PetState AntigravityMonitor::classify_tools(const std::vector<std::string>& tools) {
    auto is_choice = [](const std::string& t) {
        auto n = lower_ascii(t);
        return n == "ask_question" || n == "question" || n == "elicitation" ||
               n.find("choice") != std::string::npos || n.find("question") != std::string::npos;
    };
    auto is_reading = [](const std::string& t) {
        auto n = lower_ascii(t);
        return n == "read_file" || n == "read_transcript" || n == "search_web" ||
               n == "list_directory" || n == "fetch_web_page" || n == "read_resource" ||
               n == "list_resources" || n == "search_marketplace" || n == "list_plugin_accounts" ||
               n.find("read") != std::string::npos || n.find("search") != std::string::npos ||
               n.find("browse") != std::string::npos || n.find("list") != std::string::npos;
    };
    auto is_working = [](const std::string& t) {
        auto n = lower_ascii(t);
        return n == "run_command" || n == "write_file" || n == "edit_file" ||
               n == "apply_patch" || n == "manage_task" || n == "invoke_subagent" ||
               n == "run_workflow" || n.find("write") != std::string::npos ||
               n.find("edit") != std::string::npos || n.find("run") != std::string::npos ||
               n.find("execute") != std::string::npos || n.find("task") != std::string::npos;
    };

    bool has_choice = false;
    bool has_reading = false;
    bool has_working = false;
    for (const auto& tool : tools) {
        if (is_choice(tool)) has_choice = true;
        else if (is_working(tool)) has_working = true;
        else if (is_reading(tool)) has_reading = true;
    }

    if (has_choice) return PetState::NOTIFY;
    if (has_working) return PetState::WORKING;
    if (has_reading) return PetState::READING;
    return PetState::THINKING;
}

void AntigravityMonitor::refresh_summaries(bool force) {
    const auto db_path = fs::path(home_dir_) / "conversation_summaries.db";
    const DbStamp cur = make_db_stamp(db_path);
    if (!cur.db.exists) {
        if (summaries_loaded_ || !summaries_cache_.empty()) {
            summaries_cache_.clear();
            summaries_stamp_ = {};
            summaries_loaded_ = true;
        }
        return;
    }
    if (!force && summaries_loaded_ && cur == summaries_stamp_) {
        return;
    }
    summaries_cache_ = load_summaries(home_dir_);
    summaries_stamp_ = cur;
    summaries_loaded_ = true;
}

double AntigravityMonitor::read_annotation_view_time_cached(const std::string& cid) {
    const fs::path ann = fs::path(home_dir_) / "annotations" / (cid + ".pbtxt");
    const FileStamp cur = make_file_stamp(ann);
    auto it = annotation_cache_.find(cid);
    if (it != annotation_cache_.end() && it->second.stamp == cur) {
        return it->second.view_time;
    }
    const double vt = cur.exists ? read_annotation_view_time(home_dir_, cid) : 0.0;
    annotation_cache_[cid] = {cur, vt};
    return vt;
}

std::string AntigravityMonitor::find_latest_conversation(const std::string& workspace_hint,
                                                         const std::string& window_title_hint,
                                                         bool force_summaries) {
    if (kind_ == EnvKind::ANTIGRAVITY_APP) {
        if (const char* pinned = std::getenv("AIGIRL_AGY_APP_TRANSCRIPT"); pinned && *pinned) {
            std::error_code ec;
            return fs::is_regular_file(pinned, ec) ? pinned : "";
        }
    } else {
        if (const char* pinned = std::getenv("AIGIRL_AGY_CLI_TRANSCRIPT"); pinned && *pinned) {
            std::error_code ec;
            return fs::is_regular_file(pinned, ec) ? pinned : "";
        }
    }

    const fs::path brain = fs::path(home_dir_) / "brain";
    std::error_code ec;
    if (!fs::is_directory(brain, ec)) return "";

    refresh_summaries(force_summaries);
    const auto& summaries = summaries_cache_;
    const double now = now_sec();

    struct Candidate {
        std::string path;
        double score{0.0};
        bool matches_ws{false};
        bool matches_title{false};
    };

    std::vector<Candidate> candidates;
    fs::directory_iterator it(brain, fs::directory_options::skip_permission_denied, ec), end;
    while (!ec && it != end) {
        if (it->is_directory(ec)) {
            const auto cid = it->path().filename().string();
            const auto transcript = it->path() / ".system_generated" / "logs" / "transcript.jsonl";
            if (fs::is_regular_file(transcript, ec)) {
                bool skip = false;
                bool ws_match = false;
                bool title_match = false;
                double bonus = 0.0;

                if (auto s_it = summaries.find(cid); s_it != summaries.end()) {
                    if (kind_ == EnvKind::ANTIGRAVITY_APP &&
                        (s_it->second.source == "CORTEX_TRAJECTORY_SOURCE_CLI" ||
                         !s_it->second.parent_conversation_id.empty() ||
                         s_it->second.nesting_depth > 0)) {
                        skip = true;
                    }
                    ws_match = workspace_matches(s_it->second.workspace_uris, workspace_hint);
                    if (kind_ == EnvKind::ANTIGRAVITY_APP && !window_title_hint.empty()) {
                        title_match = window_title_matches_summary(window_title_hint, s_it->second);
                    }
                    if (s_it->second.status.find("RUNNING") != std::string::npos ||
                        s_it->second.status.find("WAITING") != std::string::npos) {
                        bonus = 5.0;
                    }
                }
                if (!skip) {
                    const double mt = file_mtime_sec(transcript);
                    const double view_time = (kind_ == EnvKind::ANTIGRAVITY_APP)
                        ? read_annotation_view_time_cached(cid)
                        : 0.0;
                    if (mt > 0.0 || view_time > 0.0) {
                        // Prefer active running conversations if recently modified, or whichever
                        // conversation the user most recently opened/viewed in annotations.
                        const double tx_score = (mt > 0.0 && now - mt < 30.0) ? (mt + bonus) : mt;
                        const double effective = std::max(tx_score, view_time);
                        candidates.push_back({transcript.string(), effective, ws_match, title_match});
                    }
                }
            }
        }
        it.increment(ec);
    }

    if (candidates.empty()) return "";

    const bool any_title_match = std::any_of(candidates.begin(), candidates.end(),
        [](const Candidate& c) { return c.matches_title; });
    const bool any_ws_match = !any_title_match && !workspace_hint.empty() &&
        std::any_of(candidates.begin(), candidates.end(), [](const Candidate& c) { return c.matches_ws; });

    const Candidate* best = nullptr;
    for (const auto& c : candidates) {
        if (any_title_match && !c.matches_title) continue;
        if (any_ws_match && !c.matches_ws) continue;
        if (!best || c.score > best->score) best = &c;
    }
    return best ? best->path : "";
}

std::string AntigravityMonitor::find_latest_log() const {
    if (kind_ == EnvKind::ANTIGRAVITY_APP) {
        const auto ls_log = fs::path(ide_log_dir_) / "language_server.log";
        std::error_code ec;
        return fs::is_regular_file(ls_log, ec) ? ls_log.string() : "";
    }

    const auto log_dir = fs::path(home_dir_) / "log";
    const auto single_log = fs::path(home_dir_) / "cli.log";
    std::string latest;
    double max_mt = 0.0;
    std::error_code ec;
    if (fs::is_directory(log_dir, ec)) {
        fs::directory_iterator it(log_dir, fs::directory_options::skip_permission_denied, ec), end;
        while (!ec && it != end) {
            if (it->is_regular_file(ec)) {
                const auto fname = it->path().filename().string();
                if (fname.starts_with("cli-") && fname.ends_with(".log")) {
                    double mt = file_mtime_sec(it->path());
                    if (mt > max_mt) {
                        max_mt = mt;
                        latest = it->path().string();
                    }
                }
            }
            ec.clear();
            it.increment(ec);
        }
    }
    if (!latest.empty()) return latest;
    return fs::is_regular_file(single_log, ec) ? single_log.string() : "";
}

void AntigravityMonitor::read_settings() {
    if (kind_ != EnvKind::ANTIGRAVITY_CLI) return;
    const auto settings_file = fs::path(home_dir_) / "settings.json";
    const FileStamp cur = make_file_stamp(settings_file);
    if (!cur.exists || cur == last_settings_stamp_) return;
    last_settings_stamp_ = cur;
    last_settings_mtime_ = cur.mtime;
    std::ifstream in(settings_file);
    auto j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_object() && j.contains("model") && j["model"].is_string()) {
        const auto m = j["model"].get<std::string>();
        if (!m.empty()) raw_model_ = m;
    }
}

void AntigravityMonitor::scan_placeholder_models(double now, bool force) {
    if (kind_ != EnvKind::ANTIGRAVITY_APP) return;
    if (!force && placeholder_db_scanned_ && now < next_placeholder_scan_) return;
    placeholder_db_scanned_ = true;
    next_placeholder_scan_ = now + 30.0;

    const fs::path conv_dir = fs::path(home_dir_) / "conversations";
    std::error_code ec;
    if (!fs::is_directory(conv_dir, ec)) return;

    std::vector<std::pair<double, fs::path>> dbs;
    fs::directory_iterator it(conv_dir, fs::directory_options::skip_permission_denied, ec), end;
    while (!ec && it != end) {
        if (it->is_regular_file(ec) && it->path().extension() == ".db") {
            dbs.emplace_back(file_mtime_sec(it->path()), it->path());
        }
        ec.clear();
        it.increment(ec);
    }
    std::sort(dbs.begin(), dbs.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    if (dbs.size() > 25) dbs.resize(25);

    static const std::string_view marker("\x0a\x0amodel_enum\x12", 13);
    static const std::regex label_re(
        R"((?:Gemini\s+(?:\d+(?:\.\d+)?\s+)?[A-Za-z]+\s*\([^)]+\)|Claude\s+(?:Opus|Sonnet|Haiku)\s+\d+(?:\.\d+)?\s*\([^)]+\)|Orchestrator\s*\([^)]+\)))");
    static const std::regex id_re(R"([0-9a-f]{16}.{1,4}((?:claude|gemini)-[a-z0-9.-]+))");

    for (const auto& [mtime, db_path] : dbs) {
        (void)mtime;
        const std::string key = path_utf8(db_path);
        const DbStamp cur_stamp = make_db_stamp(db_path);
        if (auto sit = scanned_placeholder_dbs_.find(key);
            sit != scanned_placeholder_dbs_.end() && sit->second == cur_stamp) {
            continue;
        }
        scanned_placeholder_dbs_[key] = cur_stamp;
        sqlite3* db = nullptr;
        if (sqlite3_open_v2(path_utf8(db_path).c_str(), &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) {
            if (db) sqlite3_close(db);
            continue;
        }
        sqlite3_busy_timeout(db, 50);
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, "SELECT data FROM gen_metadata WHERE data IS NOT NULL ORDER BY idx DESC LIMIT 40",
                               -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                const auto* raw = static_cast<const char*>(sqlite3_column_blob(stmt, 0));
                const int raw_len = sqlite3_column_bytes(stmt, 0);
                if (!raw || raw_len <= static_cast<int>(marker.size()) + 4) continue;
                const std::string_view blob(raw, static_cast<size_t>(raw_len));
                const size_t pos = blob.find(marker);
                if (pos == std::string_view::npos || pos + marker.size() + 1 >= blob.size()) continue;
                const size_t val_len = static_cast<unsigned char>(blob[pos + marker.size()]);
                const size_t val_start = pos + marker.size() + 1;
                if (val_len == 0 || val_start + val_len > blob.size()) continue;
                const std::string enum_id(blob.substr(val_start, val_len));
                if (!enum_id.starts_with("MODEL_PLACEHOLDER_M")) continue;

                const size_t w_start = pos > 200 ? pos - 200 : 0;
                const size_t w_end = std::min(blob.size(), val_start + val_len + 320);
                std::string window;
                window.reserve(w_end - w_start);
                for (size_t i = w_start; i < w_end; ++i) {
                    const unsigned char ch = static_cast<unsigned char>(blob[i]);
                    window.push_back((ch >= 0x20 && ch <= 0x7e) ? static_cast<char>(ch) : ' ');
                }
                std::smatch m;
                std::string found;
                if (std::regex_search(window, m, label_re)) {
                    found = m[0].str();
                } else if (std::regex_search(window, m, id_re)) {
                    found = m[1].str();
                }
                if (!found.empty()) {
                    auto cur = placeholder_models_.find(enum_id);
                    if (cur == placeholder_models_.end() ||
                        (cur->second.find('(') == std::string::npos && found.find('(') != std::string::npos)) {
                        placeholder_models_[enum_id] = found;
                    }
                }
            }
        }
        if (stmt) sqlite3_finalize(stmt);
        sqlite3_close(db);
    }
}

std::string AntigravityMonitor::resolve_state_model(const std::string& raw, double now) {
    if (raw.empty()) return "";
    if (!raw.starts_with("MODEL_PLACEHOLDER_")) return raw;
    if (!placeholder_db_scanned_) scan_placeholder_models(now, true);
    if (auto it = placeholder_models_.find(raw); it != placeholder_models_.end()) {
        return it->second;
    }
    scan_placeholder_models(now, false);
    if (auto it = placeholder_models_.find(raw); it != placeholder_models_.end()) {
        return it->second;
    }
    return "";
}

void AntigravityMonitor::read_app_state(double now, bool conversation_switched) {
    if (kind_ != EnvKind::ANTIGRAVITY_APP) return;
    const auto state_file = fs::path(home_dir_) / "antigravity_state.pbtxt";
    const FileStamp cur_stamp = make_file_stamp(state_file);
    if (!cur_stamp.exists) return;

    const double mt = cur_stamp.mtime;
    const bool file_changed = !state_initialized_ || cur_stamp != last_state_stamp_;
    std::string selected = last_state_placeholder_;
    if (file_changed) {
        std::ifstream in(state_file);
        if (!in) return;
        std::string line;
        selected.clear();
        static const std::regex selected_re(R"RAW(last_selected_agent_model\s*:\s*"?([A-Za-z0-9_./()-]+)"?)RAW");
        while (std::getline(in, line)) {
            std::smatch m;
            if (std::regex_search(line, m, selected_re)) {
                selected = m[1].str();
                break;
            }
        }
        last_state_stamp_ = cur_stamp;
        if (mt > 0.0) last_settings_mtime_ = mt;
    }
    if (selected.empty()) return;

    const bool changed = !state_initialized_ || file_changed || selected != last_state_placeholder_;
    const bool selection_switched = state_initialized_ && selected != last_state_placeholder_;
    const double tx_mt = !transcript_path_.empty() ? file_mtime_sec(transcript_path_) : 0.0;

    if (!changed && !conversation_switched) {
        if (!transcript_has_model_) {
            if (const auto resolved = resolve_state_model(selected, now); !resolved.empty()) {
                raw_model_ = resolved;
            }
        }
        return;
    }

    const auto resolved = resolve_state_model(selected, now);
    if (!resolved.empty()) {
        if (!state_initialized_) {
            if (!transcript_has_model_ || raw_model_.empty() || (mt > 0.0 && mt >= tx_mt)) {
                raw_model_ = resolved;
            }
        } else if (selection_switched || !transcript_has_model_ || (mt > 0.0 && mt > tx_mt)) {
            raw_model_ = resolved;
        }
    }
    last_state_placeholder_ = selected;
    if (mt > 0.0) last_settings_mtime_ = mt;
    state_initialized_ = true;
}

void AntigravityMonitor::read_log(double now) {
    std::error_code exists_ec;
    if (kind_ == EnvKind::ANTIGRAVITY_APP) {
        if (log_path_.empty() || now >= next_log_discovery_) {
            next_log_discovery_ = now + 2.0;
            const auto latest = find_latest_log();
            if (latest != log_path_) {
                log_path_ = latest;
                log_offset_ = 0;
                confirmation_pending_ = false;
                confirmation_step_ = -1;
            }
        }
    } else if (log_path_.empty() || now >= next_log_discovery_ || !fs::is_regular_file(log_path_, exists_ec)) {
        next_log_discovery_ = now + 2.0;
        const auto latest = find_latest_log();
        if (latest != log_path_) {
            log_path_ = latest;
            log_offset_ = 0;
            confirmation_pending_ = false;
            confirmation_step_ = -1;
        }
    }
    if (log_path_.empty()) return;

    std::error_code ec;
    const auto sz = fs::file_size(log_path_, ec);
    if (ec) return;
    if (sz < log_offset_) {
        log_offset_ = 0;
        confirmation_pending_ = false;
        confirmation_step_ = -1;
    }
    if (log_offset_ == 0 && sz > 65536) {
        log_offset_ = sz - 65536;
    }
    if (sz == log_offset_) return;

    std::ifstream f(log_path_, std::ios::binary);
    if (!f) return;
    f.seekg(log_offset_);
    std::string line;
    static const std::regex label_re(R"RAW(label="([^"]+)")RAW");
    static const std::regex surf_re(R"RAW(Surfacing tool confirmation: "([^"]+)" at step (\d+))RAW");
    static const std::regex resp_re(R"RAW(Responding to tool confirmation:[^\n]+stepIdx=(\d+))RAW");

    while (std::getline(f, line)) {
        if (f.eof()) break;
        log_offset_ = static_cast<std::uintmax_t>(f.tellg());

        if (kind_ == EnvKind::ANTIGRAVITY_CLI) {
            std::smatch m;
            if (std::regex_search(line, m, label_re)) {
                raw_model_ = m[1].str();
            }
            if (std::regex_search(line, m, surf_re)) {
                try {
                    int64_t step = std::stoll(m[2].str());
                    if (step >= confirmation_step_) {
                        confirmation_step_ = step;
                        confirmation_pending_ = true;
                        confirmation_time_ = now;
                    }
                } catch (...) {}
            } else if (std::regex_search(line, m, resp_re)) {
                try {
                    int64_t step = std::stoll(m[1].str());
                    if (step >= confirmation_step_) {
                        confirmation_pending_ = false;
                    }
                } catch (...) {}
            }
        }

        if (line.find("streamGenerateContent") != std::string::npos &&
            line.find("llm_monitor") == std::string::npos &&
            line.find("sir_flash_lite") == std::string::npos &&
            line.find("severe_internal_risks") == std::string::npos) {
            last_stream_time_ = now;
        }
    }
}

void AntigravityMonitor::process_step(const nlohmann::json& step, bool replay, double now) {
    if (!step.is_object()) return;
    const auto type = json_str(step, "type");
    if (type == "CHECKPOINT") return;

    const auto source = json_str(step, "source");
    const auto status = json_str(step, "status");
    const int64_t idx = json_i64(step, "step_index", -1);
    const double ts = parse_iso_time(json_str(step, "created_at"));
    const double fallback_ts = file_mtime_sec(transcript_path_);
    if (ts > 0.0) last_event_time_ = ts;
    else if (fallback_ts > 0.0) last_event_time_ = fallback_ts;
    else last_event_time_ = now;

    if (source == "USER_INPUT" || source == "USER_EXPLICIT" || type == "USER_INPUT") {
        const auto content = json_str(step, "content");
        // Detect IDE/CLI model selection change marker inside user context.
        static const std::regex model_change_re(
            R"(changed setting `?(?:Model Selection|model)`? from [^\n]+? to ([^\n`<]+?)(?:\.(?:\s|<|$)|<|$))",
            std::regex::icase);
        std::smatch m;
        if (std::regex_search(content, m, model_change_re)) {
            std::string model = m[1].str();
            while (!model.empty() && std::isspace(static_cast<unsigned char>(model.back()))) model.pop_back();
            if (!model.empty()) {
                raw_model_ = model;
                transcript_has_model_ = true;
                if (!replay && kind_ == EnvKind::ANTIGRAVITY_APP &&
                    last_state_placeholder_.starts_with("MODEL_PLACEHOLDER_") &&
                    !placeholder_models_.contains(last_state_placeholder_)) {
                    placeholder_models_[last_state_placeholder_] = model;
                }
            }
        }

        turn_active_ = true;
        awaiting_final_response_ = true;
        turn_completed_ = false;
        has_pending_tools_ = false;
        pending_tools_state_ = PetState::THINKING;
        recent_tool_until_ = 0.0;

        if (!replay && idx != last_thanks_step_ && (ts <= 0.0 || now - ts < 30.0)) {
            const auto prompt = extract_user_prompt(content);
            if (is_thanks_message(prompt)) {
                last_thanks_step_ = idx;
                thanks_until_ = now + 1.3;
            }
        }
        return;
    }

    if (type == "PLANNER_RESPONSE") {
        if (step.contains("model") && step["model"].is_string()) {
            const auto m = step["model"].get<std::string>();
            if (!m.empty()) {
                raw_model_ = m;
                transcript_has_model_ = true;
                if (!replay && kind_ == EnvKind::ANTIGRAVITY_APP &&
                    last_state_placeholder_.starts_with("MODEL_PLACEHOLDER_") &&
                    !placeholder_models_.contains(last_state_placeholder_)) {
                    placeholder_models_[last_state_placeholder_] = m;
                }
            }
        }

        std::vector<std::string> tools;
        if (step.contains("tool_calls") && step["tool_calls"].is_array()) {
            for (const auto& tc : step["tool_calls"]) {
                if (tc.is_object()) {
                    const auto name = json_str(tc, "name");
                    if (!name.empty()) tools.push_back(name);
                }
            }
        }

        if (tools.empty() && status == "DONE") {
            if (!replay && awaiting_final_response_) {
                ++completion_serial_;
                completion_observed_at_ = now;
            }
            awaiting_final_response_ = false;
            turn_completed_ = true;
            turn_active_ = false;
            has_pending_tools_ = false;
            confirmation_pending_ = false;
            last_stream_time_ = 0;
            recent_tool_until_ = 0;
        } else if (status == "ERROR" || status == "FAILED" ||
                   status == "CANCELLED" || status == "CANCELED") {
            awaiting_final_response_ = false;
            turn_completed_ = false;
            turn_active_ = false;
            has_pending_tools_ = false;
            confirmation_pending_ = false;
            last_stream_time_ = 0;
            recent_tool_until_ = 0;
        } else if (!tools.empty()) {
            const auto tool_state = classify_tools(tools);
            turn_active_ = true;
            awaiting_final_response_ = true;
            turn_completed_ = false;
            has_pending_tools_ = true;
            pending_tools_state_ = tool_state;
            if (!replay && (tool_state == PetState::READING || tool_state == PetState::WORKING)) {
                recent_tool_activity_ = tool_state;
                recent_tool_until_ = now + 1.2;
            }
        } else {
            has_pending_tools_ = false;
            pending_tools_state_ = PetState::THINKING;
            turn_active_ = true;
            awaiting_final_response_ = true;
            turn_completed_ = false;
        }
        return;
    }

    if (!turn_completed_ && (type == "GENERIC" || type == "SYSTEM_MESSAGE")) {
        // Tool response arrived; pending tool finished, model resumes thinking.
        if (status == "DONE") {
            has_pending_tools_ = false;
            pending_tools_state_ = PetState::THINKING;
            confirmation_pending_ = false;
        }
        turn_active_ = true;
    }
}

void AntigravityMonitor::read_transcript(double now) {
    std::error_code ec;
    const auto sz = fs::file_size(transcript_path_, ec);
    if (ec) return;
    if (sz < transcript_offset_) {
        transcript_offset_ = 0;
        transcript_loaded_ = false;
        turn_active_ = false;
        awaiting_final_response_ = false;
        turn_completed_ = false;
        has_pending_tools_ = false;
        recent_tool_until_ = 0.0;
        thanks_until_ = 0.0;
    }
    if (transcript_loaded_ && sz == transcript_offset_) return;
    std::ifstream f(transcript_path_, std::ios::binary);
    if (!f) return;
    const bool replay = !transcript_loaded_;
    transcript_loaded_ = true;
    if (sz == transcript_offset_) return;
    constexpr std::uintmax_t kMaxInitialReplay = 1024ULL * 1024;
    if (replay && transcript_offset_ == 0 && sz > kMaxInitialReplay) {
        f.seekg(static_cast<std::streamoff>(sz - kMaxInitialReplay));
        std::string discard;
        if (std::getline(f, discard)) {
            const auto pos = f.tellg();
            if (pos >= 0) transcript_offset_ = static_cast<std::uintmax_t>(pos);
        }
    } else {
        f.seekg(transcript_offset_);
    }
    std::string line;
    while (std::getline(f, line)) {
        if (f.eof()) break;
        transcript_offset_ = static_cast<std::uintmax_t>(f.tellg());
        auto parsed = nlohmann::json::parse(line, nullptr, false);
        if (parsed.is_object()) {
            process_step(parsed, replay, now);
        }
    }
}

std::string AntigravityMonitor::query_summary_status() {
    if (conversation_id_.empty()) return "";
    refresh_summaries(false);
    if (auto it = summaries_cache_.find(conversation_id_); it != summaries_cache_.end()) {
        return it->second.status;
    }
    return "";
}

bool AntigravityMonitor::has_running_db_step() {
    if (conversation_id_.empty()) return false;
    const auto db_path = fs::path(home_dir_) / "conversations" / (conversation_id_ + ".db");
    const DbStamp cur = make_db_stamp(db_path);
    if (!cur.db.exists) {
        cached_step_conv_id_ = conversation_id_;
        cached_step_db_stamp_ = cur;
        cached_step_running_ = false;
        cached_step_valid_ = true;
        return false;
    }
    if (cached_step_valid_ && cached_step_conv_id_ == conversation_id_ && cached_step_db_stamp_ == cur) {
        return cached_step_running_;
    }
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(path_utf8(db_path).c_str(), &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return false;
    }
    sqlite3_busy_timeout(db, 100);
    bool running = false;
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "SELECT status FROM steps ORDER BY idx DESC LIMIT 1";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            int status = sqlite3_column_int(stmt, 0);
            running = (status == 1 || status == 2);
        }
    }
    if (stmt) sqlite3_finalize(stmt);
    sqlite3_close(db);
    cached_step_conv_id_ = conversation_id_;
    cached_step_db_stamp_ = cur;
    cached_step_running_ = running;
    cached_step_valid_ = true;
    return running;
}

bool AntigravityMonitor::is_turn_active() const {
    return activity_ != PetState::IDLE;
}

PetState AntigravityMonitor::display_activity() const {
    if (activity_ == PetState::THINKING && now_sec() < recent_tool_until_) {
        return recent_tool_activity_;
    }
    return activity_;
}

void AntigravityMonitor::poll(const std::string& workspace_hint, const std::string& window_title_hint) {
    const double now = now_sec();
    read_settings();
    read_log(now);

    const bool title_changed = (kind_ == EnvKind::ANTIGRAVITY_APP &&
                                !window_title_hint.empty() &&
                                window_title_hint != last_window_title_hint_);
    if (kind_ == EnvKind::ANTIGRAVITY_APP && !window_title_hint.empty()) {
        last_window_title_hint_ = window_title_hint;
    }

    bool conversation_switched = false;
    std::error_code tx_ec;
    if (title_changed || now >= next_discovery_ || transcript_path_.empty() || !fs::exists(transcript_path_, tx_ec)) {
        next_discovery_ = now + 0.5;
        const auto latest = find_latest_conversation(workspace_hint, window_title_hint, title_changed);
        if (latest != transcript_path_) {
            conversation_switched = true;
            transcript_path_ = latest;
            if (kind_ == EnvKind::ANTIGRAVITY_APP) {
                last_window_title_hint_ = window_title_hint;
            }
            transcript_offset_ = 0;
            transcript_loaded_ = false;
            transcript_has_model_ = false;
            turn_active_ = false;
            awaiting_final_response_ = false;
            turn_completed_ = false;
            has_pending_tools_ = false;
            pending_tools_state_ = PetState::THINKING;
            recent_tool_until_ = 0.0;
            thanks_until_ = 0.0;
            last_thanks_step_ = -1;
            last_event_time_ = 0.0;

            conversation_id_.clear();
            if (!transcript_path_.empty()) {
                // Path: <home>/brain/<conv-id>/.system_generated/logs/transcript.jsonl
                auto p = fs::path(transcript_path_);
                conversation_id_ = p.parent_path().parent_path().parent_path().filename().string();
            }
        }
    }

    tx_ec.clear();
    if (!transcript_path_.empty() && fs::exists(transcript_path_, tx_ec)) {
        read_transcript(now);
    }

    read_app_state(now, conversation_switched);

    const auto summary_status = query_summary_status();
    const bool summary_running = summary_status.find("RUNNING") != std::string::npos;
    const bool summary_waiting = summary_status.find("WAITING") != std::string::npos;
    const bool summary_idle = summary_status.find("IDLE") != std::string::npos;
    const double transcript_age = !transcript_path_.empty() ? (now - file_mtime_sec(transcript_path_)) : 9999.0;

    if (confirmation_pending_ && (now - confirmation_time_) >= 180.0) {
        confirmation_pending_ = false;
    }

    PetState next_state = PetState::IDLE;
    const bool active_fresh = turn_active_ && (now - last_event_time_) < 300.0 &&
                              (!summary_idle || transcript_age < 3.0);

    // The summaries database may still report RUNNING just after the final response.
    if (turn_completed_ && now - completion_observed_at_ < 3.0) {
        next_state = PetState::IDLE;
    } else if (confirmation_pending_ || summary_waiting) {
        next_state = PetState::NOTIFY;
    } else if (has_pending_tools_ && (active_fresh || summary_running || (transcript_age < 15.0 && !summary_idle))) {
        next_state = pending_tools_state_;
    } else if (summary_running || active_fresh || has_running_db_step()) {
        next_state = PetState::THINKING;
    } else if ((now - last_stream_time_) < 3.0 && !summary_idle) {
        next_state = PetState::THINKING;
    } else {
        turn_active_ = false;
        has_pending_tools_ = false;
    }

    if (thanks_until_ > now && next_state != PetState::NOTIFY) {
        next_state = PetState::PETTED;
    }

    activity_ = next_state;
}

SessionInfo AntigravityMonitor::session() const {
    SessionInfo info;
    info.source = kind_ == EnvKind::ANTIGRAVITY_APP ? SessionSource::ANTIGRAVITY_APP : SessionSource::ANTIGRAVITY_CLI;
    info.id = conversation_id_;
    info.path = transcript_path_;
    info.has_rollout = !transcript_path_.empty();
    info.model = raw_model_;
    info.sprite = display_activity();
    info.last_event_time = last_event_time_;
    info.completion_serial = completion_serial_;
    if (turn_completed_ && (activity_ == PetState::IDLE || activity_ == PetState::PETTED))
        info.state = TaskState::COMPLETED;
    else if (confirmation_pending_ && activity_ == PetState::NOTIFY) info.state = TaskState::WAITING_APPROVAL;
    else if (has_pending_tools_ && is_turn_active()) info.state = TaskState::TOOL_CALL;
    else if (activity_ == PetState::THINKING) info.state = TaskState::THINKING;
    else if (is_turn_active()) info.state = TaskState::WORKING;
    else info.state = info.has_rollout ? TaskState::IDLE : TaskState::OFFLINE;
    info.reason = info.has_rollout ? "antigravity_monitor.observation" : "no_conversation";
    return info;
}

} // namespace aigirl
