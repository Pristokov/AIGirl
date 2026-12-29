// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "claude_watcher.hpp"
#include "platform.hpp"
#include "process.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <regex>
#include <unordered_map>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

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

std::string json_str(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object()) return {};
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_string()) ? it->get<std::string>() : std::string{};
}

bool json_bool(const nlohmann::json& obj, const char* key, bool fallback = false) {
    if (!obj.is_object()) return fallback;
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_boolean()) ? it->get<bool>() : fallback;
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

std::pair<double, std::uintmax_t> file_stat_pair(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return {0.0, 0};
    const auto modified = fs::last_write_time(path, ec);
    if (ec) return {0.0, 0};
    const double mt = std::chrono::duration<double>(
        fs::file_time_type::clock::to_sys(modified).time_since_epoch()).count();
    const auto sz = fs::file_size(path, ec);
    return {mt, ec ? 0 : sz};
}

double file_mtime_sec(const fs::path& path) {
    return file_stat_pair(path).first;
}

std::string default_claude_home() {
    if (const char* override_dir = std::getenv("AIGIRL_CLAUDE_HOME"); override_dir && *override_dir) {
        return override_dir;
    }
    if (const char* cfg_dir = std::getenv("CLAUDE_CONFIG_DIR"); cfg_dir && *cfg_dir) {
        return cfg_dir;
    }
    return path_utf8(utf8_to_path(user_home_dir()) / ".claude");
}

std::string normalize_path_for_match(std::string p) {
    std::replace(p.begin(), p.end(), '\\', '/');
#ifdef _WIN32
    p = lower_ascii(std::move(p));
#endif
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    return p;
}

std::string encode_project_dir_name(std::string p) {
    std::string out;
    out.reserve(p.size());
    for (unsigned char c : p) {
        if (c == '/' || c == '\\' || c == ':' || c == ' ') out.push_back('-');
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

bool paths_overlap(const std::string& left, const std::string& right) {
    if (left.empty() || right.empty()) return false;
    const auto a = normalize_path_for_match(left);
    const auto b = normalize_path_for_match(right);
    if (a.empty() || b.empty()) return false;
    return a == b || a.starts_with(b + "/") || b.starts_with(a + "/");
}

bool is_real_model_name(const std::string& model) {
    if (model.empty()) return false;
    const auto low = lower_ascii(model);
    return low != "<synthetic>" && low != "synthetic" && low != "none";
}

bool is_local_command_text(const std::string& text) {
    return text.find("<local-command-caveat>") != std::string::npos ||
           text.find("<local-command-stdout>") != std::string::npos ||
           text.find("<local-command-stderr>") != std::string::npos ||
           text.find("<command-name>") != std::string::npos;
}

std::string extract_model_from_local_stdout(const std::string& text) {
    if (text.find("<local-command-stdout>") == std::string::npos &&
        lower_ascii(text).find("set model to") == std::string::npos) {
        return {};
    }
    static const std::regex quoted_re(
        R"((?:set|switched)\s+model\s+to\s+[`']([^`'\r\n<]+)[`'])",
        std::regex::icase);
    static const std::regex unquoted_re(
        R"((?:set|switched)\s+model\s+to\s+([^\r\n<]+?)(?:\s+and\s+saved|\s*\(|</local-command-stdout>|\.(?:\s|$|<)|<|\r|\n|$))",
        std::regex::icase);
    std::smatch m;
    if (std::regex_search(text, m, quoted_re) || std::regex_search(text, m, unquoted_re)) {
        std::string model = m[1].str();
        while (!model.empty() && std::isspace(static_cast<unsigned char>(model.front()))) model.erase(model.begin());
        while (!model.empty() && std::isspace(static_cast<unsigned char>(model.back()))) model.pop_back();
        if (is_real_model_name(model)) return model;
    }
    return {};
}

std::string extract_user_text(const nlohmann::json& content) {
    if (content.is_string()) return content.get<std::string>();
    if (!content.is_array()) return {};
    std::string combined;
    for (const auto& block : content) {
        if (block.is_object() && json_str(block, "type") == "text") {
            if (!combined.empty()) combined.push_back('\n');
            combined += json_str(block, "text");
        }
    }
    return combined;
}

bool tool_result_interrupted(const nlohmann::json& block) {
    if (!json_bool(block, "is_error", false)) return false;
    const auto it = block.find("content");
    if (it == block.end()) return false;
    std::string text = it->is_string() ? it->get<std::string>() : extract_user_text(*it);
    const auto low = lower_ascii(text);
    return low.find("request interrupted") != std::string::npos ||
           low.find("interrupted by user") != std::string::npos ||
           low.find("user rejected") != std::string::npos ||
           low.find("declined by user") != std::string::npos;
}

struct LiveSessionHint {
    std::string cwd;
    bool alive{false};
};

std::string peek_session_cwd(const fs::path& jsonl_path) {
    std::ifstream f(jsonl_path, std::ios::binary);
    if (!f) return {};
    std::string line;
    for (int i = 0; i < 24 && std::getline(f, line); ++i) {
        if (line.empty()) continue;
        auto parsed = nlohmann::json::parse(line, nullptr, false);
        if (parsed.is_object()) {
            const auto cwd = json_str(parsed, "cwd");
            if (!cwd.empty()) return cwd;
        }
    }
    return {};
}

#ifdef _WIN32
std::string escape_ps_single(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}
#else
std::string escape_sh_single(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

std::string quote_cmd_arg(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\' || c == '$' || c == '`') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}
#endif

bool write_file_atomic(const fs::path& dst, const std::string& contents, std::string& error_out, bool executable = false) {
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    const fs::path tmp = dst.parent_path() / (path_text(dst.filename()) + ".aigirl.tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error_out = "Не удалось записать файл: " + path_text(tmp);
            return false;
        }
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        out.flush();
        if (!out) {
            error_out = "Ошибка записи файла: " + path_text(tmp);
            out.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
#ifndef _WIN32
    if (executable) {
        ::chmod(tmp.c_str(), 0755);
    }
#else
    (void)executable;
#endif
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fs::remove(tmp, ec);
        error_out = "Не удалось заменить файл: " + path_text(dst);
        return false;
    }
#else
    fs::rename(tmp, dst, ec);
    if (ec) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        error_out = "Не удалось заменить файл: " + path_text(dst);
        return false;
    }
#endif
    return true;
}

std::optional<double> parse_reset_epoch(const nlohmann::json& val) {
    if (val.is_number()) {
        double v = val.get<double>();
        if (!std::isfinite(v) || v <= 0.0) return std::nullopt;
        if (v > 1e12) v /= 1000.0; // milliseconds -> seconds
        return v;
    }
    if (val.is_string()) {
        const double parsed = parse_iso_time(val.get<std::string>());
        if (parsed > 0.0) return parsed;
    }
    return std::nullopt;
}

std::optional<double> parse_remaining_percent(const nlohmann::json& bucket) {
    if (!bucket.is_object()) return std::nullopt;
    for (const char* key : {"used_percentage", "usedPercentage", "used_percent", "usedPercent"}) {
        if (auto it = bucket.find(key); it != bucket.end() && it->is_number()) {
            const double used = it->get<double>();
            if (std::isfinite(used)) return std::clamp(100.0 - used, 0.0, 100.0);
        }
    }
    for (const char* key : {"remaining_percentage", "remainingPercentage", "remaining_percent", "remainingPercent"}) {
        if (auto it = bucket.find(key); it != bucket.end() && it->is_number()) {
            const double rem = it->get<double>();
            if (std::isfinite(rem)) return std::clamp(rem, 0.0, 100.0);
        }
    }
    if (auto it = bucket.find("utilization"); it != bucket.end() && it->is_number()) {
        double u = it->get<double>();
        if (std::isfinite(u)) {
            if (u >= 0.0 && u <= 1.0) u *= 100.0;
            return std::clamp(100.0 - u, 0.0, 100.0);
        }
    }
    return std::nullopt;
}

nlohmann::json normalize_claude_bucket(const nlohmann::json& bucket, int window_minutes, double now_epoch) {
    if (!bucket.is_object()) return nlohmann::json{};
    const auto rem = parse_remaining_percent(bucket);
    if (!rem) return nlohmann::json{};
    long long resets_at = 0;
    for (const char* rk : {"resets_at", "resetsAt", "reset_time", "resetTime"}) {
        if (auto it = bucket.find(rk); it != bucket.end()) {
            if (auto ep = parse_reset_epoch(*it)) {
                resets_at = static_cast<long long>(std::llround(*ep));
                break;
            }
        }
    }
    const bool expired = (resets_at > 0 && now_epoch >= static_cast<double>(resets_at));
    return {
        {"remaining_percent", expired ? nlohmann::json(nullptr) : nlohmann::json(*rem)},
        {"window_minutes", window_minutes},
        {"resets_at", resets_at}
    };
}

} // namespace

ClaudeMonitor::ClaudeMonitor()
    : home_dir_(default_claude_home()) {
    read_settings();
    if (!settings_model_.empty()) raw_model_ = settings_model_;
}

void ClaudeMonitor::set_home_dir(const std::string& custom_home) {
    std::string resolved = custom_home.empty() ? default_claude_home() : custom_home;
    while (resolved.size() > 1 && (resolved.back() == '/' || resolved.back() == '\\')) {
        resolved.pop_back();
    }
    if (resolved == home_dir_) return;
    home_dir_ = std::move(resolved);
    transcript_path_.clear();
    session_id_.clear();
    cwd_.clear();
    settings_model_.clear();
    last_settings_mtime_ = 0.0;
    last_settings_size_ = 0;
    last_hook_settings_mtime_ = -1.0;
    last_hook_settings_size_ = 0;
    hook_checked_ = false;
    next_discovery_ = 0.0;
    raw_model_.clear();
    cached_limits_ = nlohmann::json::object();
    last_limits_mtime_ = 0.0;
    last_limits_size_ = 0;
    last_limits_path_.clear();
    next_local_usage_scan_ = 0.0;
    five_hour_messages_ = 0;
    five_hour_tokens_ = 0;
    seven_day_messages_ = 0;
    seven_day_tokens_ = 0;
    local_session_cost_usd_ = -1.0;
    hook_installed_ = false;
    next_hook_check_ = 0.0;
    usage_file_cache_.clear();
    live_session_cache_.clear();
    session_cwd_cache_.clear();
    reset_session_state();
    read_settings();
    if (!settings_model_.empty()) raw_model_ = settings_model_;
    const double now = now_sec();
    read_rate_limits(now);
    read_local_usage_summary(now);
}

void ClaudeMonitor::reset_session_state() {
    transcript_offset_ = 0;
    transcript_loaded_ = false;
    transcript_has_model_ = false;
    effort_.clear();
    activity_ = PetState::IDLE;
    recent_tool_activity_ = PetState::THINKING;
    recent_tool_until_ = 0.0;
    turn_active_ = false;
    awaiting_final_response_ = false;
    turn_completed_ = false;
    turn_error_ = false;
    turn_interrupted_ = false;
    has_pending_tools_ = false;
    waiting_approval_ = false;
    pending_tools_state_ = PetState::THINKING;
    pending_tool_ids_.clear();
    last_event_time_ = 0.0;
    thanks_until_ = 0.0;
    last_thanks_uuid_.clear();
}

bool ClaudeMonitor::is_thanks_message(const std::string& text) {
    if (text.empty()) return false;
    const std::string lower = to_lower_utf8(text);
    static const std::vector<std::string> thanks_keywords = {
        "спасибо", "пасиб", "пасибо", "сяп", "благодар", "от души",
        "thank you", "thanks", "thx", "tysm", "дякую"
    };
    for (const auto& kw : thanks_keywords) {
        if (lower.find(kw) != std::string::npos) return true;
    }
    return false;
}

PetState ClaudeMonitor::classify_tools(const std::vector<std::string>& tools) {
    auto is_choice = [](const std::string& t) {
        const auto n = lower_ascii(t);
        return n == "askuserquestion" || n == "ask_question" || n == "question" ||
               n == "exitplanmode" || n == "elicitation" ||
               n.find("question") != std::string::npos || n.find("choice") != std::string::npos;
    };
    auto is_reading = [](const std::string& t) {
        const auto n = lower_ascii(t);
        return n == "read" || n == "grep" || n == "glob" || n == "ls" ||
               n == "webfetch" || n == "websearch" || n == "toolsearch" ||
               n == "readmcpresource" || n == "listmcpresources" ||
               n.find("read") != std::string::npos || n.find("search") != std::string::npos ||
               n.find("fetch") != std::string::npos || n.find("list") != std::string::npos;
    };
    auto is_working = [](const std::string& t) {
        const auto n = lower_ascii(t);
        return n == "bash" || n == "edit" || n == "write" || n == "multiedit" ||
               n == "notebookedit" || n == "task" || n == "agent" || n == "skill" ||
               n == "todowrite" || n == "killshell" || n == "bashoutput" ||
               n.find("write") != std::string::npos || n.find("edit") != std::string::npos ||
               n.find("bash") != std::string::npos || n.find("run") != std::string::npos ||
               n.find("execute") != std::string::npos || n.find("create") != std::string::npos;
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

void ClaudeMonitor::read_settings() {
    const fs::path settings_path = utf8_path(home_dir_) / "settings.json";
    const auto [mtime, size] = file_stat_pair(settings_path);
    if (mtime <= 0.0 || (mtime == last_settings_mtime_ && size == last_settings_size_)) return;
    last_settings_mtime_ = mtime;
    last_settings_size_ = size;

    std::ifstream f(settings_path, std::ios::binary);
    if (!f) return;
    auto parsed = nlohmann::json::parse(f, nullptr, false);
    if (!parsed.is_object()) return;

    const std::string model = json_str(parsed, "model");
    if (is_real_model_name(model)) {
        settings_model_ = model;
        if (!transcript_has_model_) {
            raw_model_ = settings_model_;
        }
    }
}

std::string ClaudeMonitor::find_latest_session(const std::string& workspace_hint) {
    if (const char* pinned = std::getenv("AIGIRL_CLAUDE_TRANSCRIPT"); pinned && *pinned) {
        std::error_code ec;
        const fs::path p = utf8_path(pinned);
        return fs::is_regular_file(p, ec) ? path_text(p) : "";
    }

    const fs::path home_path = utf8_path(home_dir_);
    const fs::path projects = home_path / "projects";
    std::error_code ec;
    if (!fs::is_directory(projects, ec)) return "";

    // Cached live session files (only re-read a session .json when its mtime/size changes).
    std::unordered_map<std::string, LiveSessionHint> live_sessions;
    {
        const fs::path sessions_dir = home_path / "sessions";
        std::error_code s_ec;
        std::unordered_set<std::string> seen_live_files;
        if (fs::is_directory(sessions_dir, s_ec)) {
            fs::directory_iterator it(sessions_dir, fs::directory_options::skip_permission_denied, s_ec), end;
            while (!s_ec && it != end) {
                if (it->is_regular_file(s_ec) && it->path().extension() == ".json") {
                    const std::string fkey = path_text(it->path());
                    seen_live_files.insert(fkey);
                    const auto [mt, sz] = file_stat_pair(it->path());
                    auto cit = live_session_cache_.find(fkey);
                    if (cit == live_session_cache_.end() || cit->second.mtime != mt || cit->second.size != sz) {
                        CachedLiveSessionFile entry{mt, sz, {}, {}, -1};
                        const auto stem = path_text(it->path().stem());
                        if (!stem.empty() && std::all_of(stem.begin(), stem.end(), [](unsigned char c) { return std::isdigit(c); })) {
                            try { entry.pid = std::stoll(stem); } catch (...) {}
                        }
                        std::ifstream f(it->path(), std::ios::binary);
                        if (f) {
                            auto parsed = nlohmann::json::parse(f, nullptr, false);
                            if (parsed.is_object()) {
                                entry.sid = json_str(parsed, "sessionId");
                                entry.cwd = json_str(parsed, "cwd");
                                if (auto pit = parsed.find("pid"); pit != parsed.end() && pit->is_number_integer()) {
                                    entry.pid = pit->get<int64_t>();
                                }
                            }
                        }
                        cit = live_session_cache_.insert_or_assign(fkey, std::move(entry)).first;
                    }
                    if (!cit->second.sid.empty() && cit->second.pid > 0 &&
                        is_pid_alive(static_cast<pid_t>(cit->second.pid))) {
                        live_sessions[cit->second.sid] = LiveSessionHint{cit->second.cwd, true};
                    }
                }
                s_ec.clear();
                it.increment(s_ec);
            }
        }
        for (auto it = live_session_cache_.begin(); it != live_session_cache_.end();) {
            if (!seen_live_files.contains(it->first)) it = live_session_cache_.erase(it);
            else ++it;
        }
    }
    const std::string encoded_hint = workspace_hint.empty()
        ? std::string{}
        : lower_ascii(encode_project_dir_name(normalize_path_for_match(workspace_hint)));

    struct Candidate {
        std::string path;
        std::string sid;
        double mtime{0.0};
        bool live{false};
        bool ws_match{false};
    };

    std::vector<Candidate> candidates;
    std::unordered_set<std::string> seen_jsonl;
    auto consider_file = [&](const fs::path& file, const std::string& project_dir_name) {
        if (file.extension() != ".jsonl") return;
        const auto [mt, sz] = file_stat_pair(file);
        if (mt <= 0.0) return;

        const std::string fpath = path_text(file);
        seen_jsonl.insert(fpath);
        const std::string sid = path_text(file.stem());
        auto live_it = live_sessions.find(sid);
        const bool is_live = (live_it != live_sessions.end() && live_it->second.alive);

        bool ws_match = false;
        if (!workspace_hint.empty()) {
            if (is_live && paths_overlap(live_it->second.cwd, workspace_hint)) {
                ws_match = true;
            } else if (!encoded_hint.empty() && lower_ascii(project_dir_name).find(encoded_hint) != std::string::npos) {
                ws_match = true;
            } else if (is_live || mt > 0.0) {
                auto cit = session_cwd_cache_.find(fpath);
                if (cit == session_cwd_cache_.end() || cit->second.mtime != mt || cit->second.size != sz) {
                    cit = session_cwd_cache_.insert_or_assign(
                        fpath, CachedSessionCwd{mt, sz, peek_session_cwd(file)}).first;
                }
                if (paths_overlap(cit->second.cwd, workspace_hint)) {
                    ws_match = true;
                }
            }
        }
        candidates.push_back({fpath, sid, mt, is_live, ws_match});
    };

    fs::directory_iterator proj_it(projects, fs::directory_options::skip_permission_denied, ec), end;
    while (!ec && proj_it != end) {
        if (proj_it->is_directory(ec)) {
            const std::string proj_name = path_text(proj_it->path().filename());
            std::error_code inner_ec;
            fs::directory_iterator it(proj_it->path(), fs::directory_options::skip_permission_denied, inner_ec);
            while (!inner_ec && it != end) {
                if (it->is_regular_file(inner_ec)) {
                    consider_file(it->path(), proj_name);
                } else if (it->is_directory(inner_ec) && path_text(it->path().filename()) == "sessions") {
                    std::error_code sess_ec;
                    fs::directory_iterator sit(it->path(), fs::directory_options::skip_permission_denied, sess_ec);
                    while (!sess_ec && sit != end) {
                        if (sit->is_regular_file(sess_ec)) {
                            consider_file(sit->path(), proj_name);
                        }
                        sess_ec.clear();
                        sit.increment(sess_ec);
                    }
                }
                inner_ec.clear();
                it.increment(inner_ec);
            }
        }
        ec.clear();
        proj_it.increment(ec);
    }

    for (auto it = session_cwd_cache_.begin(); it != session_cwd_cache_.end();) {
        if (!seen_jsonl.contains(it->first)) it = session_cwd_cache_.erase(it);
        else ++it;
    }

    if (candidates.empty()) return "";

    const bool any_live = std::any_of(candidates.begin(), candidates.end(), [](const Candidate& c) { return c.live; });
    const bool any_live_ws = !workspace_hint.empty() && std::any_of(candidates.begin(), candidates.end(),
        [](const Candidate& c) { return c.live && c.ws_match; });
    const bool any_ws = !workspace_hint.empty() && std::any_of(candidates.begin(), candidates.end(),
        [](const Candidate& c) { return c.ws_match; });

    const Candidate* best = nullptr;
    for (const auto& c : candidates) {
        if (any_live_ws) {
            if (!c.live || !c.ws_match) continue;
        } else if (any_live) {
            if (!c.live) continue;
        } else if (any_ws) {
            if (!c.ws_match) continue;
        }
        if (!best || c.mtime > best->mtime) best = &c;
    }
    return best ? best->path : "";
}

void ClaudeMonitor::process_record(const nlohmann::json& record, bool replay, double now) {
    if (!record.is_object()) return;
    const auto type = json_str(record, "type");
    if (type.empty()) return;

    const auto sid = json_str(record, "sessionId");
    if (!sid.empty()) session_id_ = sid;
    const auto cwd = json_str(record, "cwd");
    if (!cwd.empty()) cwd_ = cwd;

    const double ts = parse_iso_time(json_str(record, "timestamp"));
    const double fallback_ts = file_mtime_sec(utf8_path(transcript_path_));
    if (ts > 0.0) last_event_time_ = std::max(last_event_time_, ts);
    else if (fallback_ts > 0.0) last_event_time_ = std::max(last_event_time_, fallback_ts);

    if (type == "cost-state") {
        if (!transcript_has_model_) {
            if (auto mu = record.find("modelUsage"); mu != record.end() && mu->is_object()) {
                for (auto it = mu->begin(); it != mu->end(); ++it) {
                    if (is_real_model_name(it.key())) {
                        raw_model_ = it.key();
                        transcript_has_model_ = true;
                        break;
                    }
                }
            }
        }
        return;
    }

    if (type == "system") {
        const auto subtype = json_str(record, "subtype");
        if (subtype == "local_command") {
            const auto content = json_str(record, "content");
            if (const auto m = extract_model_from_local_stdout(content); !m.empty()) {
                raw_model_ = m;
                transcript_has_model_ = true;
            }
            return;
        }
        if (subtype == "turn_duration") {
            if (!replay && awaiting_final_response_ && !turn_error_ && !turn_interrupted_) {
                ++completion_serial_;
                completion_observed_at_ = now;
            }
            awaiting_final_response_ = false;
            turn_completed_ = !turn_error_ && !turn_interrupted_;
            turn_active_ = false;
            has_pending_tools_ = false;
            waiting_approval_ = false;
            pending_tool_ids_.clear();
            recent_tool_until_ = 0.0;
            return;
        }
        if (subtype == "api_error" || json_str(record, "level") == "error") {
            const bool retrying = record.contains("retryInMs") && record["retryInMs"].is_number();
            if (!retrying) {
                turn_error_ = true;
                turn_active_ = false;
                awaiting_final_response_ = false;
                turn_completed_ = false;
                has_pending_tools_ = false;
                waiting_approval_ = false;
                pending_tool_ids_.clear();
                recent_tool_until_ = 0.0;
            }
        }
        return;
    }

    if (type == "user") {
        if (json_bool(record, "isSidechain", false)) return;
        const auto msg = record.find("message");
        if (msg == record.end() || !msg->is_object()) return;
        const auto content_it = msg->find("content");
        if (content_it == msg->end()) return;

        const std::string text = extract_user_text(*content_it);
        if (const auto m = extract_model_from_local_stdout(text); !m.empty()) {
            raw_model_ = m;
            transcript_has_model_ = true;
            return;
        }
        if (json_bool(record, "isMeta", false) || is_local_command_text(text)) {
            return;
        }

        if (content_it->is_array()) {
            bool saw_tool_result = false;
            bool saw_interrupt = false;
            bool saw_user_text = false;
            for (const auto& block : *content_it) {
                if (!block.is_object()) continue;
                const auto btype = json_str(block, "type");
                if (btype == "tool_result") {
                    saw_tool_result = true;
                    const auto tuid = json_str(block, "tool_use_id");
                    if (!tuid.empty()) pending_tool_ids_.erase(tuid);
                    if (tool_result_interrupted(block)) saw_interrupt = true;
                } else if (btype == "text") {
                    const auto bt = json_str(block, "text");
                    if (!bt.empty() && !is_local_command_text(bt)) saw_user_text = true;
                }
            }
            if (saw_tool_result && !saw_user_text) {
                if (saw_interrupt) {
                    turn_interrupted_ = true;
                    turn_active_ = false;
                    awaiting_final_response_ = false;
                    turn_completed_ = false;
                    has_pending_tools_ = false;
                    waiting_approval_ = false;
                    pending_tool_ids_.clear();
                    recent_tool_until_ = 0.0;
                } else {
                    if (pending_tool_ids_.empty()) {
                        has_pending_tools_ = false;
                        waiting_approval_ = false;
                        pending_tools_state_ = PetState::THINKING;
                    }
                    turn_active_ = true;
                    turn_completed_ = false;
                    turn_error_ = false;
                    turn_interrupted_ = false;
                    if (last_event_time_ <= 0.0) last_event_time_ = now;
                }
                return;
            }
        }

        // Ignore pure empty/interrupt placeholders that aren't real prompts.
        if (text.empty() && content_it->is_string()) return;
        if (text.find("[Request interrupted by user") != std::string::npos) {
            turn_interrupted_ = true;
            turn_active_ = false;
            awaiting_final_response_ = false;
            turn_completed_ = false;
            has_pending_tools_ = false;
            waiting_approval_ = false;
            pending_tool_ids_.clear();
            recent_tool_until_ = 0.0;
            return;
        }

        turn_active_ = true;
        awaiting_final_response_ = true;
        turn_completed_ = false;
        turn_error_ = false;
        turn_interrupted_ = false;
        has_pending_tools_ = false;
        waiting_approval_ = false;
        pending_tool_ids_.clear();
        pending_tools_state_ = PetState::THINKING;
        recent_tool_until_ = 0.0;
        if (last_event_time_ <= 0.0) last_event_time_ = now;

        const std::string uuid = json_str(record, "uuid");
        if (!replay && (uuid.empty() || uuid != last_thanks_uuid_) && (ts <= 0.0 || now - ts < 30.0)) {
            if (is_thanks_message(text)) {
                last_thanks_uuid_ = uuid;
                thanks_until_ = now + 1.3;
            }
        }
        return;
    }

    if (type == "assistant") {
        if (json_bool(record, "isSidechain", false)) return;
        const auto msg_it = record.find("message");
        if (msg_it == record.end() || !msg_it->is_object()) return;
        const auto& msg = *msg_it;

        const std::string model = json_str(msg, "model");
        if (is_real_model_name(model)) {
            raw_model_ = model;
            transcript_has_model_ = true;
        }
        if (const auto eff = json_str(record, "perTurnEffort"); !eff.empty()) {
            effort_ = eff;
        } else if (auto oc = msg.find("output_config"); oc != msg.end() && oc->is_object()) {
            if (const auto oeff = json_str(*oc, "effort"); !oeff.empty()) effort_ = oeff;
        }

        const bool is_error = json_bool(record, "isApiErrorMessage", false) ||
                              !json_str(record, "error").empty();
        if (is_error) {
            turn_error_ = true;
            awaiting_final_response_ = false;
            turn_completed_ = false;
            turn_active_ = false;
            has_pending_tools_ = false;
            waiting_approval_ = false;
            pending_tool_ids_.clear();
            recent_tool_until_ = 0.0;
            return;
        }

        std::vector<std::string> tools;
        if (auto cit = msg.find("content"); cit != msg.end() && cit->is_array()) {
            for (const auto& block : *cit) {
                if (!block.is_object()) continue;
                if (json_str(block, "type") == "tool_use") {
                    const auto name = json_str(block, "name");
                    const auto id = json_str(block, "id");
                    if (!name.empty()) tools.push_back(name);
                    if (!id.empty()) pending_tool_ids_.insert(id);
                }
            }
        }

        const std::string stop_reason = json_str(msg, "stop_reason");
        if (!tools.empty()) {
            const PetState tool_state = classify_tools(tools);
            turn_active_ = true;
            awaiting_final_response_ = true;
            turn_completed_ = false;
            turn_error_ = false;
            turn_interrupted_ = false;
            has_pending_tools_ = true;
            waiting_approval_ = (tool_state == PetState::NOTIFY);
            pending_tools_state_ = tool_state;
            if (!replay && (tool_state == PetState::READING || tool_state == PetState::WORKING)) {
                recent_tool_activity_ = tool_state;
                recent_tool_until_ = now + 1.2;
            }
        } else if (stop_reason == "end_turn" || stop_reason == "stop_sequence") {
            if (!replay && awaiting_final_response_) {
                ++completion_serial_;
                completion_observed_at_ = now;
            }
            awaiting_final_response_ = false;
            turn_completed_ = true;
            turn_error_ = false;
            turn_interrupted_ = false;
            turn_active_ = false;
            has_pending_tools_ = false;
            waiting_approval_ = false;
            pending_tool_ids_.clear();
            recent_tool_until_ = 0.0;
        } else {
            turn_active_ = true;
            awaiting_final_response_ = true;
            turn_completed_ = false;
            turn_error_ = false;
            turn_interrupted_ = false;
            if (pending_tool_ids_.empty()) {
                has_pending_tools_ = false;
                waiting_approval_ = false;
                pending_tools_state_ = PetState::THINKING;
            }
        }
    }
}

void ClaudeMonitor::read_transcript(double now) {
    const fs::path path = utf8_path(transcript_path_);
    std::error_code ec;
    const auto sz = fs::file_size(path, ec);
    if (ec) return;
    if (sz < transcript_offset_) {
        reset_session_state();
        if (!settings_model_.empty()) raw_model_ = settings_model_;
    }
    if (transcript_loaded_ && sz == transcript_offset_) return;

    std::ifstream f(path, std::ios::binary);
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
        f.seekg(static_cast<std::streamoff>(transcript_offset_));
    }
    std::string line;
    while (std::getline(f, line)) {
        if (f.eof()) break;
        const auto pos = f.tellg();
        if (pos >= 0) transcript_offset_ = static_cast<std::uintmax_t>(pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        auto parsed = nlohmann::json::parse(line, nullptr, false);
        if (parsed.is_object()) {
            process_record(parsed, replay, now);
        }
    }
}

bool ClaudeMonitor::is_turn_active() const {
    return activity_ != PetState::IDLE;
}

PetState ClaudeMonitor::display_activity() const {
    if (activity_ == PetState::THINKING && now_sec() < recent_tool_until_) {
        return recent_tool_activity_;
    }
    return activity_;
}

std::string ClaudeMonitor::limits_cache_path(const std::string& home_dir) {
    if (const char* override_file = std::getenv("AIGIRL_CLAUDE_LIMITS_FILE"); override_file && *override_file) {
        return override_file;
    }
    const std::string base = home_dir.empty() ? default_claude_home() : home_dir;
    return path_utf8(utf8_to_path(base) / "aigirl-rate-limits.json");
}

nlohmann::json ClaudeMonitor::parse_rate_limits_json(const nlohmann::json& payload, double now_epoch) {
    nlohmann::json result = {{"source", "claude"}};
    if (!payload.is_object()) return result;

    const nlohmann::json* rl = &payload;
    if (auto it = payload.find("rate_limits"); it != payload.end() && it->is_object()) {
        rl = &(*it);
    }

    auto apply_bucket = [&](std::initializer_list<const char*> keys, const char* out_key, int window_minutes) {
        for (const char* k : keys) {
            if (auto it = rl->find(k); it != rl->end() && it->is_object()) {
                auto norm = normalize_claude_bucket(*it, window_minutes, now_epoch);
                if (norm.is_object()) {
                    result[out_key] = std::move(norm);
                    return;
                }
            }
        }
    };
    apply_bucket({"five_hour", "fiveHour", "primary"}, "primary", 300);
    apply_bucket({"seven_day", "sevenDay", "weekly", "secondary"}, "secondary", 10080);

    if (auto cit = payload.find("cost"); cit != payload.end() && cit->is_object()) {
        if (auto tc = cit->find("total_cost_usd"); tc != cit->end() && tc->is_number()) {
            const double usd = tc->get<double>();
            if (std::isfinite(usd) && usd >= 0.0) result["session_cost_usd"] = usd;
        }
    } else if (auto tc = payload.find("total_cost_usd"); tc != payload.end() && tc->is_number()) {
        const double usd = tc->get<double>();
        if (std::isfinite(usd) && usd >= 0.0) result["session_cost_usd"] = usd;
    }

    if (auto cw = payload.find("context_window"); cw != payload.end() && cw->is_object()) {
        if (auto up = cw->find("used_percentage"); up != cw->end() && up->is_number()) {
            const double pct = up->get<double>();
            if (std::isfinite(pct)) result["context_used_percent"] = std::clamp(pct, 0.0, 100.0);
        }
    }

    return result;
}

bool ClaudeMonitor::is_limits_hook_installed(const std::string& home_dir) {
    const std::string base = home_dir.empty() ? default_claude_home() : home_dir;
    const fs::path settings_path = utf8_to_path(base) / "settings.json";
    std::ifstream f(settings_path, std::ios::binary);
    if (!f) return false;
    auto parsed = nlohmann::json::parse(f, nullptr, false);
    if (!parsed.is_object()) return false;
    const auto sl = parsed.find("statusLine");
    if (sl == parsed.end() || !sl->is_object()) return false;
    const std::string cmd = json_str(*sl, "command");
    return cmd.find("aigirl-statusline") != std::string::npos;
}

bool ClaudeMonitor::install_limits_hook(const std::string& home_dir, std::string& error_out) {
    error_out.clear();
    const std::string base = home_dir.empty() ? default_claude_home() : home_dir;
    const fs::path home_path = utf8_to_path(base);
    const fs::path settings_path = home_path / "settings.json";
    const fs::path backup_path = home_path / "settings.json.aigirl-backup";
    const fs::path prev_json_path = home_path / "aigirl-statusline-prev.json";
    const fs::path out_path = utf8_to_path(limits_cache_path(base));
    std::error_code ec;
    fs::create_directories(home_path, ec);

    nlohmann::json settings = nlohmann::json::object();
    std::string raw_settings;
    if (fs::exists(settings_path, ec)) {
        std::ifstream f(settings_path, std::ios::binary);
        if (!f) {
            error_out = "Не удалось прочитать settings.json";
            return false;
        }
        raw_settings.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        if (!raw_settings.empty()) {
            auto parsed = nlohmann::json::parse(raw_settings, nullptr, false);
            if (!parsed.is_object()) {
                error_out = "settings.json повреждён — файл не изменён";
                return false;
            }
            settings = std::move(parsed);
        }
        if (!fs::exists(backup_path, ec)) {
            std::string backup_err;
            write_file_atomic(backup_path, raw_settings, backup_err, false);
        }
    }

    // Preserve any existing non-AIGirl statusLine command so it keeps rendering normally.
    std::string prev_cmd;
    if (auto sl = settings.find("statusLine"); sl != settings.end() && sl->is_object()) {
        const std::string existing_cmd = json_str(*sl, "command");
        if (!existing_cmd.empty() && existing_cmd.find("aigirl-statusline") == std::string::npos) {
            prev_cmd = existing_cmd;
            std::string prev_err;
            if (!write_file_atomic(prev_json_path, sl->dump(2) + "\n", prev_err, false)) {
                error_out = prev_err;
                return false;
            }
        }
    }
    if (prev_cmd.empty() && fs::exists(prev_json_path, ec)) {
        std::ifstream pf(prev_json_path, std::ios::binary);
        auto parsed_prev = nlohmann::json::parse(pf, nullptr, false);
        if (parsed_prev.is_object()) {
            prev_cmd = json_str(parsed_prev, "command");
        }
    }

#ifdef _WIN32
    const fs::path script_path = home_path / "aigirl-statusline.ps1";
    const fs::path prev_cmd_path = home_path / "aigirl-statusline-prev.txt";
    if (!prev_cmd.empty()) {
        if (!write_file_atomic(prev_cmd_path, prev_cmd, error_out, false)) return false;
    } else {
        fs::remove(prev_cmd_path, ec);
    }
    std::string script =
        "$ErrorActionPreference = 'SilentlyContinue'\r\n"
        "$out = " + escape_ps_single(path_utf8(out_path)) + "\r\n"
        "$prevFile = " + escape_ps_single(path_utf8(prev_cmd_path)) + "\r\n"
        "$raw = [Console]::In.ReadToEnd()\r\n"
        "if (-not [string]::IsNullOrWhiteSpace($raw)) {\r\n"
        "    if ($raw -match '\"rate_limits\"' -and $raw -match '\"(five_hour|seven_day)\"') {\r\n"
        "        $tmp = \"$out.$PID.tmp\"\r\n"
        "        [System.IO.File]::WriteAllText($tmp, $raw, (New-Object System.Text.UTF8Encoding($false)))\r\n"
        "        Move-Item -Force -Path $tmp -Destination $out\r\n"
        "    }\r\n"
        "    if (Test-Path -LiteralPath $prevFile) {\r\n"
        "        $cmd = (Get-Content -Raw -LiteralPath $prevFile).Trim()\r\n"
        "        if ($cmd) {\r\n"
        "            $psi = New-Object System.Diagnostics.ProcessStartInfo\r\n"
        "            $psi.FileName = 'cmd.exe'\r\n"
        "            $psi.Arguments = '/d /c ' + $cmd\r\n"
        "            $psi.UseShellExecute = $false\r\n"
        "            $psi.RedirectStandardInput = $true\r\n"
        "            $psi.RedirectStandardOutput = $true\r\n"
        "            $psi.CreateNoWindow = $true\r\n"
        "            $p = [System.Diagnostics.Process]::Start($psi)\r\n"
        "            $p.StandardInput.Write($raw)\r\n"
        "            $p.StandardInput.Close()\r\n"
        "            $stdout = $p.StandardOutput.ReadToEnd()\r\n"
        "            $p.WaitForExit()\r\n"
        "            if ($stdout) { [Console]::Out.Write($stdout) }\r\n"
        "        }\r\n"
        "    }\r\n"
        "}\r\n";
    if (!write_file_atomic(script_path, script, error_out, false)) return false;
    const std::string command = "powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" +
                                path_utf8(script_path) + "\"";
#else
    const fs::path script_path = home_path / "aigirl-statusline.sh";
    const fs::path prev_cmd_path = home_path / "aigirl-statusline-prev.cmd";
    if (!prev_cmd.empty()) {
        if (!write_file_atomic(prev_cmd_path, prev_cmd, error_out, false)) return false;
    } else {
        fs::remove(prev_cmd_path, ec);
    }
    std::string script =
        "#!/bin/sh\n"
        "OUT=" + escape_sh_single(path_utf8(out_path)) + "\n"
        "PREV=" + escape_sh_single(path_utf8(prev_cmd_path)) + "\n"
        "TMP=$(mktemp \"${OUT}.XXXXXX\" 2>/dev/null || printf '%s.%s' \"$OUT\" \"$$\")\n"
        "cat > \"$TMP\"\n"
        "if grep -q '\"rate_limits\"' \"$TMP\" 2>/dev/null && grep -qE '\"(five_hour|seven_day)\"' \"$TMP\" 2>/dev/null; then\n"
        "  cp -f \"$TMP\" \"${OUT}.next\" && mv -f \"${OUT}.next\" \"$OUT\"\n"
        "fi\n"
        "if [ -s \"$PREV\" ]; then\n"
        "  CMD=$(cat \"$PREV\")\n"
        "  sh -c \"$CMD\" < \"$TMP\"\n"
        "fi\n"
        "rm -f \"$TMP\"\n"
        "exit 0\n";
    if (!write_file_atomic(script_path, script, error_out, true)) return false;
    const std::string command = "sh " + quote_cmd_arg(path_utf8(script_path));
#endif

    settings["statusLine"] = {{"type", "command"}, {"command", command}};
    return write_file_atomic(settings_path, settings.dump(2) + "\n", error_out, false);
}

bool ClaudeMonitor::remove_limits_hook(const std::string& home_dir, std::string& error_out) {
    error_out.clear();
    const std::string base = home_dir.empty() ? default_claude_home() : home_dir;
    const fs::path home_path = utf8_to_path(base);
    const fs::path settings_path = home_path / "settings.json";
    const fs::path prev_json_path = home_path / "aigirl-statusline-prev.json";
    std::error_code ec;

    if (fs::exists(settings_path, ec)) {
        std::ifstream f(settings_path, std::ios::binary);
        if (!f) {
            error_out = "Не удалось прочитать settings.json";
            return false;
        }
        auto parsed = nlohmann::json::parse(f, nullptr, false);
        if (!parsed.is_object()) {
            error_out = "settings.json повреждён — файл не изменён";
            return false;
        }
        if (auto sl = parsed.find("statusLine"); sl != parsed.end() && sl->is_object()) {
            if (json_str(*sl, "command").find("aigirl-statusline") != std::string::npos) {
                bool restored = false;
                if (fs::exists(prev_json_path, ec)) {
                    std::ifstream pf(prev_json_path, std::ios::binary);
                    auto prev = nlohmann::json::parse(pf, nullptr, false);
                    if (prev.is_object()) {
                        parsed["statusLine"] = std::move(prev);
                        restored = true;
                    }
                }
                if (!restored) parsed.erase("statusLine");
                if (!write_file_atomic(settings_path, parsed.dump(2) + "\n", error_out, false)) {
                    return false;
                }
            }
        }
    }

    fs::remove(home_path / "aigirl-statusline.sh", ec);
    fs::remove(home_path / "aigirl-statusline.ps1", ec);
    fs::remove(home_path / "aigirl-statusline-prev.cmd", ec);
    fs::remove(home_path / "aigirl-statusline-prev.txt", ec);
    fs::remove(prev_json_path, ec);
    return true;
}

void ClaudeMonitor::read_rate_limits(double now) {
    if (now >= next_hook_check_) {
        next_hook_check_ = now + 5.0;
        const fs::path settings_path = utf8_to_path(home_dir_) / "settings.json";
        const auto [smt, ssz] = file_stat_pair(settings_path);
        if (!hook_checked_ || smt != last_hook_settings_mtime_ || ssz != last_hook_settings_size_) {
            hook_installed_ = is_limits_hook_installed(home_dir_);
            last_hook_settings_mtime_ = smt;
            last_hook_settings_size_ = ssz;
            hook_checked_ = true;
        }
    }

    const std::string path_str = limits_cache_path(home_dir_);
    const fs::path path = utf8_to_path(path_str);
    const auto [mt, sz] = file_stat_pair(path);
    if (mt <= 0.0) {
        if (path_str != last_limits_path_ || !cached_limits_.empty()) {
            last_limits_path_ = path_str;
            last_limits_mtime_ = 0.0;
            last_limits_size_ = 0;
            cached_limits_ = nlohmann::json::object();
        }
        return;
    }
    if (path_str == last_limits_path_ && mt == last_limits_mtime_ && sz == last_limits_size_ && !cached_limits_.empty()) {
        return;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) return;
    auto parsed = nlohmann::json::parse(f, nullptr, false);
    if (!parsed.is_object()) return;

    auto normalized = parse_rate_limits_json(parsed, now);
    if (normalized.contains("primary") || normalized.contains("secondary")) {
        normalized["updated_at"] = mt > 0.0 ? mt : now;
        cached_limits_ = std::move(normalized);
    } else if (!cached_limits_.contains("primary") && !cached_limits_.contains("secondary")) {
        cached_limits_ = std::move(normalized);
    } else {
        // Keep previously captured 5h/7d quotas if a transient update omitted them.
        if (normalized.contains("session_cost_usd")) cached_limits_["session_cost_usd"] = normalized["session_cost_usd"];
        if (normalized.contains("context_used_percent")) cached_limits_["context_used_percent"] = normalized["context_used_percent"];
    }
    last_limits_path_ = path_str;
    last_limits_mtime_ = mt;
    last_limits_size_ = sz;
}

void ClaudeMonitor::read_local_usage_summary(double now) {
    if (now < next_local_usage_scan_) return;
    next_local_usage_scan_ = now + 30.0;

    const fs::path projects = utf8_to_path(home_dir_) / "projects";
    std::error_code ec;
    if (!fs::is_directory(projects, ec)) {
        five_hour_messages_ = 0;
        five_hour_tokens_ = 0;
        seven_day_messages_ = 0;
        seven_day_tokens_ = 0;
        local_session_cost_usd_ = -1.0;
        usage_file_cache_.clear();
        return;
    }

    const double cutoff_5h = now - 5.0 * 3600.0;
    const double cutoff_7d = now - 7.0 * 86400.0;
    const std::string active_norm = transcript_path_.empty()
        ? std::string{}
        : normalize_path_for_match(transcript_path_);
    std::uint64_t m5 = 0, t5 = 0, m7 = 0, t7 = 0;
    double active_cost = -1.0;
    std::unordered_set<std::string> seen_msg_ids;
    std::unordered_set<std::string> seen_files;

    auto scan_file = [&](const fs::path& file) {
        if (file.extension() != ".jsonl") return;
        const auto [mt, sz] = file_stat_pair(file);
        if (mt <= 0.0 || mt < cutoff_7d) return;

        const std::string fkey = path_text(file);
        seen_files.insert(fkey);

        auto cit = usage_file_cache_.find(fkey);
        if (cit == usage_file_cache_.end() || cit->second.mtime != mt || cit->second.size != sz) {
            CachedUsageFile entry;
            entry.mtime = mt;
            entry.size = sz;
            std::ifstream f(file, std::ios::binary);
            if (f) {
                std::string line;
                while (std::getline(f, line)) {
                    if (line.empty()) continue;
                    const bool has_usage = line.find("\"usage\"") != std::string::npos;
                    const bool has_cost = line.find("\"totalCostUSD\"") != std::string::npos;
                    if (!has_usage && !has_cost) continue;

                    auto rec = nlohmann::json::parse(line, nullptr, false);
                    if (!rec.is_object()) continue;
                    if (has_cost) {
                        if (auto cost_it = rec.find("totalCostUSD"); cost_it != rec.end() && cost_it->is_number()) {
                            const double c = cost_it->get<double>();
                            if (std::isfinite(c) && c >= 0.0) entry.last_cost = c;
                        }
                    }
                    if (!has_usage) continue;
                    const auto msg = rec.find("message");
                    if (msg == rec.end() || !msg->is_object()) continue;
                    const auto usage = msg->find("usage");
                    if (usage == msg->end() || !usage->is_object()) continue;

                    double ts = parse_iso_time(json_str(rec, "timestamp"));
                    if (ts <= 0.0) ts = mt;
                    if (ts < cutoff_7d) continue;

                    auto add_tok = [&](const char* key) -> std::uint64_t {
                        auto it = usage->find(key);
                        if (it != usage->end() && it->is_number_unsigned()) return it->get<std::uint64_t>();
                        if (it != usage->end() && it->is_number_integer() && it->get<long long>() > 0)
                            return static_cast<std::uint64_t>(it->get<long long>());
                        return 0;
                    };
                    const std::uint64_t toks = add_tok("input_tokens") +
                                               add_tok("output_tokens") +
                                               add_tok("cache_creation_input_tokens") +
                                               add_tok("cache_read_input_tokens");
                    entry.samples.push_back({ts, toks, json_str(*msg, "id")});
                }
            }
            cit = usage_file_cache_.insert_or_assign(fkey, std::move(entry)).first;
        }

        const auto& cached = cit->second;
        if (!active_norm.empty() && normalize_path_for_match(fkey) == active_norm && cached.last_cost >= 0.0) {
            active_cost = cached.last_cost;
        }
        for (const auto& sample : cached.samples) {
            if (sample.ts < cutoff_7d) continue;
            if (!sample.msg_id.empty() && !seen_msg_ids.insert(sample.msg_id).second) continue;
            ++m7;
            t7 += sample.tokens;
            if (sample.ts >= cutoff_5h) {
                ++m5;
                t5 += sample.tokens;
            }
        }
    };

    fs::recursive_directory_iterator it(projects, fs::directory_options::skip_permission_denied, ec), end;
    while (!ec && it != end) {
        if (it->is_regular_file(ec)) {
            scan_file(it->path());
        }
        ec.clear();
        it.increment(ec);
    }

    for (auto uit = usage_file_cache_.begin(); uit != usage_file_cache_.end();) {
        if (!seen_files.contains(uit->first)) uit = usage_file_cache_.erase(uit);
        else ++uit;
    }

    five_hour_messages_ = m5;
    five_hour_tokens_ = t5;
    seven_day_messages_ = m7;
    seven_day_tokens_ = t7;
    local_session_cost_usd_ = active_cost;
}

nlohmann::json ClaudeMonitor::get_rate_limits() const {
    const double now = now_sec();
    nlohmann::json result = cached_limits_.is_object() ? cached_limits_ : nlohmann::json::object();
    result["source"] = "claude";
    result["hook_installed"] = hook_installed_;

    // Re-check expiration dynamically so stale windows clear without needing a new hook write.
    bool has_window = false;
    for (const char* key : {"primary", "secondary"}) {
        if (!result.contains(key) || !result[key].is_object()) continue;
        has_window = true;
        auto& w = result[key];
        const long long resets_at = w.value("resets_at", 0LL);
        if (resets_at > 0 && now >= static_cast<double>(resets_at)) {
            w["remaining_percent"] = nullptr;
        }
    }

    if (has_window) {
        result["usage_status"] = "available";
    } else {
        result["usage_status"] = hook_installed_ ? "awaiting_response" : "hook_not_configured";
    }

    if (five_hour_messages_ > 0 || five_hour_tokens_ > 0) {
        result["five_hour_messages"] = five_hour_messages_;
        result["five_hour_tokens"] = five_hour_tokens_;
    }
    if (seven_day_messages_ > 0 || seven_day_tokens_ > 0) {
        result["seven_day_messages"] = seven_day_messages_;
        result["seven_day_tokens"] = seven_day_tokens_;
    }
    if (!result.contains("session_cost_usd") && local_session_cost_usd_ >= 0.0) {
        result["session_cost_usd"] = local_session_cost_usd_;
    }
    return result;
}

void ClaudeMonitor::refresh_limits() {
    next_hook_check_ = 0.0;
    hook_checked_ = false;
    last_limits_mtime_ = 0.0;
    last_limits_size_ = 0;
    next_local_usage_scan_ = 0.0;
    const double now = now_sec();
    read_rate_limits(now);
    read_local_usage_summary(now);
}

void ClaudeMonitor::poll(const std::string& workspace_hint) {
    const double now = now_sec();
    read_settings();
    read_rate_limits(now);

    std::error_code tx_ec;
    if (now >= next_discovery_ || transcript_path_.empty() ||
        !fs::exists(utf8_path(transcript_path_), tx_ec)) {
        next_discovery_ = now + 0.5;
        const auto latest = find_latest_session(workspace_hint);
        if (latest != transcript_path_) {
            transcript_path_ = latest;
            session_id_.clear();
            cwd_.clear();
            reset_session_state();
            if (!settings_model_.empty()) raw_model_ = settings_model_;
            else raw_model_.clear();
            if (!transcript_path_.empty()) {
                session_id_ = path_text(utf8_path(transcript_path_).stem());
            }
        }
    }

    tx_ec.clear();
    if (!transcript_path_.empty() && fs::exists(utf8_path(transcript_path_), tx_ec)) {
        read_transcript(now);
    }

    const double transcript_age = !transcript_path_.empty()
        ? (now - file_mtime_sec(utf8_path(transcript_path_)))
        : 9999.0;
    const bool active_fresh = turn_active_ &&
        ((last_event_time_ > 0.0 && (now - last_event_time_) < 300.0) || transcript_age < 300.0);

    PetState next_state = PetState::IDLE;
    if (turn_completed_ && (now - completion_observed_at_) < 3.0) {
        next_state = PetState::IDLE;
    } else if (waiting_approval_ && active_fresh) {
        next_state = PetState::NOTIFY;
    } else if (has_pending_tools_ && active_fresh) {
        next_state = pending_tools_state_;
    } else if (active_fresh) {
        next_state = PetState::THINKING;
    } else {
        turn_active_ = false;
        has_pending_tools_ = false;
        waiting_approval_ = false;
    }

    if (thanks_until_ > now && next_state != PetState::NOTIFY) {
        next_state = PetState::PETTED;
    }

    activity_ = next_state;
    read_local_usage_summary(now);
}

SessionInfo ClaudeMonitor::session() const {
    SessionInfo info;
    info.source = SessionSource::CLAUDE_CLI;
    info.id = session_id_;
    info.cwd = cwd_;
    info.path = utf8_path(transcript_path_);
    info.has_rollout = !transcript_path_.empty();
    info.model = raw_model_;
    info.effort = effort_;
    info.sprite = display_activity();
    info.last_event_time = last_event_time_;
    info.completion_serial = completion_serial_;
    if (turn_error_) info.state = TaskState::ERROR;
    else if (turn_interrupted_) info.state = TaskState::INTERRUPTED;
    else if (turn_completed_ && (activity_ == PetState::IDLE || activity_ == PetState::PETTED))
        info.state = TaskState::COMPLETED;
    else if (waiting_approval_ && activity_ == PetState::NOTIFY) info.state = TaskState::WAITING_APPROVAL;
    else if (has_pending_tools_ && is_turn_active()) info.state = TaskState::TOOL_CALL;
    else if (activity_ == PetState::THINKING) info.state = TaskState::THINKING;
    else if (is_turn_active()) info.state = TaskState::WORKING;
    else info.state = info.has_rollout ? TaskState::IDLE : TaskState::OFFLINE;
    info.reason = info.has_rollout ? "claude_monitor.observation" : "no_conversation";
    return info;
}

} // namespace aigirl
