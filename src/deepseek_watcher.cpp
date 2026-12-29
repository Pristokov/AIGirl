// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "deepseek_watcher.hpp"
#include "platform.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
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

std::string trim_ascii(std::string s) {
    auto not_ws = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_ws));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_ws).base(), s.end());
    return s;
}

std::string unquote_yaml(std::string s) {
    s = trim_ascii(std::move(s));
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        s = s.substr(1, s.size() - 2);
    }
    return trim_ascii(std::move(s));
}

std::pair<double, std::uintmax_t> file_stat_pair(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) return {0.0, 0};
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

std::string default_deepseek_home() {
    if (const char* override_dir = std::getenv("AIGIRL_DEEPSEEK_HOME"); override_dir && *override_dir) {
        return override_dir;
    }
    if (const char* dsh_home = std::getenv("DSH_HOME"); dsh_home && *dsh_home) {
        return dsh_home;
    }
    return path_utf8(utf8_to_path(user_home_dir()) / ".dsh");
}

std::string normalize_path_for_match(std::string p) {
    std::replace(p.begin(), p.end(), '\\', '/');
#ifdef _WIN32
    p = lower_ascii(std::move(p));
#endif
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    return p;
}

bool paths_overlap(const std::string& left, const std::string& right) {
    if (left.empty() || right.empty()) return false;
    const auto a = normalize_path_for_match(left);
    const auto b = normalize_path_for_match(right);
    if (a.empty() || b.empty()) return false;
    return a == b || a.starts_with(b + "/") || b.starts_with(a + "/");
}

std::string read_text_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string json_str(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object()) return {};
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_string()) ? it->get<std::string>() : std::string{};
}

double json_time_sec(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object()) return 0.0;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_number()) return 0.0;
    double v = it->get<double>();
    if (v > 1e12) v /= 1000.0; // epoch ms -> sec
    return v;
}

// Runtime-loaded libzstd streaming decoder (uses bundled libzstd.dll on Windows and system libzstd on Linux/macOS).
struct ZstdInBuffer {
    const void* src;
    size_t size;
    size_t pos;
};
struct ZstdOutBuffer {
    void* dst;
    size_t size;
    size_t pos;
};

struct ZstdApi {
    using CreateFn = void* (*)();
    using FreeFn = size_t (*)(void*);
    using InitFn = size_t (*)(void*);
    using DecompressFn = size_t (*)(void*, ZstdOutBuffer*, ZstdInBuffer*);
    using IsErrorFn = unsigned (*)(size_t);

    CreateFn create_dstream{nullptr};
    FreeFn free_dstream{nullptr};
    InitFn init_dstream{nullptr};
    DecompressFn decompress_stream{nullptr};
    IsErrorFn is_error{nullptr};
    bool loaded{false};

    ZstdApi() {
#ifdef _WIN32
        HMODULE mod = GetModuleHandleW(L"libzstd.dll");
        if (!mod) mod = LoadLibraryW(L"libzstd.dll");
        if (!mod) mod = LoadLibraryW(L"zstd.dll");
        if (!mod) return;
        auto sym = [mod](const char* name) -> FARPROC { return GetProcAddress(mod, name); };
#elif defined(__APPLE__)
        void* mod = dlopen("libzstd.1.dylib", RTLD_LAZY | RTLD_LOCAL);
        if (!mod) mod = dlopen("/opt/homebrew/lib/libzstd.1.dylib", RTLD_LAZY | RTLD_LOCAL);
        if (!mod) mod = dlopen("/usr/local/lib/libzstd.1.dylib", RTLD_LAZY | RTLD_LOCAL);
        if (!mod) return;
        auto sym = [mod](const char* name) -> void* { return dlsym(mod, name); };
#else
        void* mod = dlopen("libzstd.so.1", RTLD_LAZY | RTLD_LOCAL);
        if (!mod) mod = dlopen("libzstd.so", RTLD_LAZY | RTLD_LOCAL);
        if (!mod) return;
        auto sym = [mod](const char* name) -> void* { return dlsym(mod, name); };
#endif
        create_dstream = reinterpret_cast<CreateFn>(sym("ZSTD_createDStream"));
        free_dstream = reinterpret_cast<FreeFn>(sym("ZSTD_freeDStream"));
        init_dstream = reinterpret_cast<InitFn>(sym("ZSTD_initDStream"));
        decompress_stream = reinterpret_cast<DecompressFn>(sym("ZSTD_decompressStream"));
        is_error = reinterpret_cast<IsErrorFn>(sym("ZSTD_isError"));
        loaded = create_dstream && free_dstream && init_dstream && decompress_stream && is_error;
    }
};

const ZstdApi& zstd_api() {
    static const ZstdApi api;
    return api;
}

fs::path find_matching_zstd_session(const fs::path& home_dir, const std::string& session_id) {
    if (session_id.empty()) return {};
    const fs::path sessions_root = home_dir / "sessions";
    std::error_code ec;
    if (!fs::is_directory(sessions_root, ec)) return {};
    fs::directory_iterator ws_it(sessions_root, fs::directory_options::skip_permission_denied, ec), end;
    while (!ec && ws_it != end) {
        if (ws_it->is_directory(ec)) {
            const fs::path cand = ws_it->path() / session_id / "session.v4.jsonl.zstd";
            std::error_code f_ec;
            if (fs::is_regular_file(cand, f_ec)) return cand;
            const fs::path plain = ws_it->path() / session_id / "session.v4.jsonl";
            if (fs::is_regular_file(plain, f_ec)) return plain;
        }
        ec.clear();
        ws_it.increment(ec);
    }
    return {};
}

struct SessionCandidate {
    std::string session_id;
    fs::path log_path;
    fs::path projcache_path;
    double mtime{0.0};
    bool ws_match{false};
    bool active{false};
};

} // namespace

DeepSeekMonitor::DeepSeekMonitor() : home_dir_(default_deepseek_home()) {}

bool DeepSeekMonitor::zstd_available() {
    return zstd_api().loaded;
}

bool DeepSeekMonitor::decompress_zstd_bytes(const char* src, size_t src_size, std::string& out) {
    out.clear();
    if (!src || src_size == 0) return false;
    const auto& api = zstd_api();
    if (!api.loaded) return false;

    void* dstream = api.create_dstream();
    if (!dstream) return false;

    constexpr size_t kMaxOutputBytes = 16u * 1024u * 1024u;
    std::vector<char> chunk(64u * 1024u);
    ZstdInBuffer in{src, src_size, 0};
    bool ok = true;
    bool produced_any = false;

    while (in.pos < in.size) {
        if (api.is_error(api.init_dstream(dstream))) {
            ok = false;
            break;
        }
        size_t ret = 1;
        while (ret != 0) {
            ZstdOutBuffer dst{chunk.data(), chunk.size(), 0};
            const size_t prev_in = in.pos;
            ret = api.decompress_stream(dstream, &dst, &in);
            if (api.is_error(ret)) {
                // Allow partial recovery if a trailing frame is currently mid-write while earlier frames decoded cleanly.
                if (!produced_any) ok = false;
                in.pos = in.size;
                break;
            }
            if (dst.pos > 0) {
                produced_any = true;
                if (out.size() + dst.pos > kMaxOutputBytes) {
                    out.append(chunk.data(), kMaxOutputBytes - out.size());
                    in.pos = in.size;
                    break;
                }
                out.append(chunk.data(), dst.pos);
            }
            if (ret != 0 && in.pos == prev_in && dst.pos == 0) {
                if (!produced_any) ok = false;
                in.pos = in.size;
                break;
            }
        }
    }

    api.free_dstream(dstream);
    return ok && produced_any;
}

DeepSeekMonitor::ParsedLogState DeepSeekMonitor::parse_session_jsonl(const std::string& jsonl) {
    ParsedLogState st;
    std::istringstream ss(jsonl);
    std::string line;
    while (std::getline(ss, line)) {
        if (line.empty()) continue;
        auto rec = nlohmann::json::parse(line, nullptr, false);
        if (!rec.is_object()) continue;

        const std::string type = json_str(rec, "type");
        if (type.empty()) continue;
        st.parsed_any = true;

        const double ts = json_time_sec(rec, "time");
        if (ts > st.last_event_time) st.last_event_time = ts;

        if (type == "session") {
            const std::string id = json_str(rec, "id");
            const std::string cwd = json_str(rec, "cwd");
            if (!id.empty()) st.session_id = id;
            if (!cwd.empty()) st.cwd = cwd;
            const double created = json_time_sec(rec, "createdAt");
            if (created > st.last_event_time) st.last_event_time = created;
        } else if (type == "model/selection") {
            if (rec.contains("data") && rec["data"].is_object()) {
                const std::string m = json_str(rec["data"], "model");
                if (!m.empty()) {
                    st.model = m;
                    st.last_model_time = ts > 0.0 ? ts : st.last_event_time;
                }
            }
        } else if (type == "turn/start") {
            st.turn_open = true;
            st.pending_calls = 0;
            st.active_question = false;
        } else if (type == "step/start") {
            st.turn_open = true;
            if (rec.contains("data") && rec["data"].is_object()) {
                const std::string m = json_str(rec["data"], "model");
                if (!m.empty()) {
                    st.model = m;
                    st.last_model_time = ts > 0.0 ? ts : st.last_event_time;
                }
            }
        } else if (type == "tool/call") {
            st.turn_open = true;
            ++st.pending_calls;
        } else if (type == "tool/result") {
            if (st.pending_calls > 0) --st.pending_calls;
        } else if (type == "turn/end") {
            st.turn_open = false;
            st.pending_calls = 0;
            st.active_question = false;
            ++st.last_turn;
        }
    }
    return st;
}

void DeepSeekMonitor::set_home_dir(const std::string& custom_home) {
    const std::string resolved = custom_home.empty() ? default_deepseek_home() : custom_home;
    if (resolved == home_dir_) return;
    home_dir_ = resolved;
    settings_model_.clear();
    last_settings_mtime_ = 0.0;
    last_settings_size_ = 0;
    next_discovery_ = 0.0;
    next_settings_dir_scan_ = 0.0;
    settings_candidates_.clear();
    settings_file_cache_.clear();
    projcache_meta_cache_.clear();
    reset_session_state();
}

void DeepSeekMonitor::reset_session_state() {
    session_id_.clear();
    session_path_.clear();
    log_path_.clear();
    projcache_path_.clear();
    cwd_.clear();
    raw_model_ = settings_model_;
    activity_ = PetState::IDLE;
    turn_open_ = false;
    has_pending_calls_ = false;
    has_active_question_ = false;
    has_retry_ = false;
    turn_completed_ = false;
    prev_turn_initialized_ = false;
    last_turn_ = 0;
    completion_observed_at_ = 0.0;
    last_event_time_ = 0.0;
    last_model_event_time_ = 0.0;
    last_cache_mtime_ = 0.0;
    last_cache_size_ = 0;
    last_log_mtime_ = 0.0;
    last_log_size_ = 0;
    zstd_newer_than_cache_ = false;
    parsed_from_log_ = false;
}

std::string DeepSeekMonitor::parse_default_model_yaml(const std::string& text) {
    enum class Scope { None, PatchEntry, SettingsAgentDefault, SettingsLlmPiAi, SettingsDefaultModel };
    Scope scope = Scope::None;
    bool entry_is_default_model = false;
    int entry_indent = -1;
    std::string found_model;

    std::istringstream ss(text);
    std::string line;
    while (std::getline(ss, line)) {
        const auto hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        if (trim_ascii(line).empty()) continue;

        int indent = 0;
        while (indent < static_cast<int>(line.size()) && line[indent] == ' ') ++indent;
        std::string trimmed = trim_ascii(line);

        if (trimmed.starts_with("- ")) {
            scope = Scope::PatchEntry;
            entry_is_default_model = false;
            entry_indent = indent;
            trimmed = trim_ascii(trimmed.substr(2));
        } else if (scope == Scope::PatchEntry && indent <= entry_indent) {
            scope = Scope::None;
            entry_is_default_model = false;
        }

        const auto colon = trimmed.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = lower_ascii(trim_ascii(trimmed.substr(0, colon)));
        const std::string val = unquote_yaml(trimmed.substr(colon + 1));

        if (scope == Scope::PatchEntry) {
            if (key == "id" && val == "agent-default-model") {
                entry_is_default_model = true;
            } else if (key == "name" && val.find("dsh-agent-default-model") != std::string::npos) {
                entry_is_default_model = true;
            } else if (entry_is_default_model && key == "model" && !val.empty()) {
                found_model = val;
            }
            continue;
        }

        if (indent == 0) {
            if (key == "agent-default-model") {
                scope = Scope::SettingsAgentDefault;
            } else if (key == "llm-pi-ai") {
                scope = Scope::SettingsLlmPiAi;
            } else {
                scope = Scope::None;
            }
            continue;
        }

        if (scope == Scope::SettingsAgentDefault && key == "model" && !val.empty()) {
            found_model = val;
        } else if (scope == Scope::SettingsLlmPiAi && key == "defaultmodel") {
            scope = Scope::SettingsDefaultModel;
        } else if (scope == Scope::SettingsDefaultModel && key == "model" && !val.empty()) {
            found_model = val;
        }
    }
    return found_model;
}

void DeepSeekMonitor::read_settings(double now) {
    const fs::path home = utf8_to_path(home_dir_);
    std::error_code ec;

    if (now >= next_settings_dir_scan_ || settings_candidates_.empty()) {
        next_settings_dir_scan_ = now + 2.0;
        settings_candidates_.clear();

        const fs::path settings_yaml = home / "settings.yaml";
        if (fs::is_regular_file(settings_yaml, ec)) {
            settings_candidates_.push_back(path_text(settings_yaml));
        }

        const fs::path profiles_dir = home / "profiles";
        ec.clear();
        if (fs::is_directory(profiles_dir, ec)) {
            fs::directory_iterator it(profiles_dir, fs::directory_options::skip_permission_denied, ec), end;
            while (!ec && it != end) {
                if (it->is_directory(ec)) {
                    const fs::path patch = it->path() / "cordis.patch.yml";
                    std::error_code f_ec;
                    if (fs::is_regular_file(patch, f_ec)) {
                        settings_candidates_.push_back(path_text(patch));
                    }
                }
                ec.clear();
                it.increment(ec);
            }
        }
    }

    double newest_mtime = 0.0;
    std::uintmax_t newest_size = 0;
    std::string best_model;
    bool any_existing = false;
    for (const auto& path_str : settings_candidates_) {
        const fs::path path = utf8_to_path(path_str);
        const auto [mt, sz] = file_stat_pair(path);
        if (mt <= 0.0) {
            settings_file_cache_.erase(path_str);
            continue;
        }
        any_existing = true;
        auto it = settings_file_cache_.find(path_str);
        if (it == settings_file_cache_.end() || it->second.mtime != mt || it->second.size != sz) {
            const std::string parsed = parse_default_model_yaml(read_text_file(path));
            it = settings_file_cache_.insert_or_assign(path_str, SettingsFileCache{mt, sz, parsed}).first;
        }
        const std::string& parsed = it->second.model;
        if (parsed.empty()) continue;
        if (best_model.empty() || mt > newest_mtime) {
            best_model = parsed;
            newest_mtime = mt;
            newest_size = sz;
        }
    }

    if (newest_mtime > 0.0 &&
        (newest_mtime != last_settings_mtime_ || newest_size != last_settings_size_ || best_model != settings_model_)) {
        const bool settings_just_changed = (last_settings_mtime_ > 0.0 && best_model != settings_model_);
        last_settings_mtime_ = newest_mtime;
        last_settings_size_ = newest_size;
        settings_model_ = best_model;
        if (raw_model_.empty() || settings_just_changed || newest_mtime > last_model_event_time_) {
            raw_model_ = settings_model_;
            last_model_event_time_ = newest_mtime;
        }
    } else if (!any_existing && !settings_model_.empty()) {
        settings_model_.clear();
        last_settings_mtime_ = 0.0;
        last_settings_size_ = 0;
    }
}

void DeepSeekMonitor::discover_session(const std::string& workspace_hint) {
    const fs::path home = utf8_to_path(home_dir_);
    std::vector<SessionCandidate> candidates;
    std::unordered_map<std::string, size_t> by_id;
    std::error_code ec;

    // 1. Scan real-time append-only session logs first (sessions/<ws>/<session-id>/session.v4.jsonl[.zstd]).
    const fs::path sessions_root = home / "sessions";
    if (fs::is_directory(sessions_root, ec)) {
        fs::directory_iterator ws_it(sessions_root, fs::directory_options::skip_permission_denied, ec), ws_end;
        while (!ec && ws_it != ws_end) {
            if (ws_it->is_directory(ec)) {
                std::error_code s_ec;
                fs::directory_iterator s_it(ws_it->path(), fs::directory_options::skip_permission_denied, s_ec), s_end;
                while (!s_ec && s_it != s_end) {
                    if (s_it->is_directory(s_ec)) {
                        const std::string sid = path_text(s_it->path().filename());
                        fs::path log_p = s_it->path() / "session.v4.jsonl.zstd";
                        std::error_code f_ec;
                        if (!fs::is_regular_file(log_p, f_ec)) {
                            log_p = s_it->path() / "session.v4.jsonl";
                        }
                        if (fs::is_regular_file(log_p, f_ec)) {
                            SessionCandidate c;
                            c.session_id = sid;
                            c.log_path = log_p;
                            c.mtime = file_mtime_sec(log_p);
                            by_id[sid] = candidates.size();
                            candidates.push_back(std::move(c));
                        }
                    }
                    s_ec.clear();
                    s_it.increment(s_ec);
                }
            }
            ec.clear();
            ws_it.increment(ec);
        }
    }

    // 2. Merge projection cache metadata (storages/session_projcache/sessions/<session-id>.json).
    const fs::path cache_dir = home / "storages" / "session_projcache" / "sessions";
    ec.clear();
    std::unordered_map<std::string, bool> seen_cache_paths;
    if (fs::is_directory(cache_dir, ec)) {
        fs::directory_iterator it(cache_dir, fs::directory_options::skip_permission_denied, ec), end;
        while (!ec && it != end) {
            if (it->is_regular_file(ec) && it->path().extension() == ".json") {
                const std::string sid = path_text(it->path().stem());
                const std::string key = path_text(it->path());
                seen_cache_paths[key] = true;
                const auto [mt, sz] = file_stat_pair(it->path());

                auto cit = projcache_meta_cache_.find(key);
                if (cit == projcache_meta_cache_.end() || cit->second.mtime != mt || cit->second.size != sz) {
                    ProjCacheMeta meta{mt, sz, {}, false};
                    std::ifstream f(it->path(), std::ios::binary);
                    if (f) {
                        auto parsed = nlohmann::json::parse(f, nullptr, false);
                        if (parsed.is_object() && parsed.contains("record") && parsed["record"].is_object()) {
                            const auto& rec = parsed["record"];
                            if (rec.contains("rows") && rec["rows"].is_object()) {
                                const auto& rows = rec["rows"];
                                if (rows.contains("workingDirectory") && rows["workingDirectory"].is_object()) {
                                    meta.cwd = json_str(rows["workingDirectory"], "val");
                                }
                                if (rows.contains("turnBoundary") && rows["turnBoundary"].is_object() &&
                                    rows["turnBoundary"].contains("val") && rows["turnBoundary"]["val"].is_object()) {
                                    const auto& tb = rows["turnBoundary"]["val"];
                                    if (auto seq = tb.find("openTurnStartSeq"); seq != tb.end() && !seq->is_null()) {
                                        meta.active = true;
                                    }
                                }
                                if (!meta.active && rows.contains("sessionStats") && rows["sessionStats"].is_object() &&
                                    rows["sessionStats"].contains("val") && rows["sessionStats"]["val"].is_object()) {
                                    const auto& st = rows["sessionStats"]["val"];
                                    if (auto pc = st.find("pendingCalls"); pc != st.end() && pc->is_object() && !pc->empty()) {
                                        meta.active = true;
                                    }
                                }
                            }
                            if (meta.cwd.empty() && rec.contains("identity") && rec["identity"].is_object()) {
                                meta.cwd = json_str(rec["identity"], "cwd");
                            }
                        }
                    }
                    cit = projcache_meta_cache_.insert_or_assign(key, std::move(meta)).first;
                }

                const bool ws_match = !workspace_hint.empty() && paths_overlap(cit->second.cwd, workspace_hint);
                const bool active = cit->second.active;

                if (auto found = by_id.find(sid); found != by_id.end()) {
                    auto& c = candidates[found->second];
                    c.projcache_path = it->path();
                    c.mtime = std::max(c.mtime, mt);
                    c.ws_match = c.ws_match || ws_match;
                    c.active = c.active || active;
                } else {
                    SessionCandidate c;
                    c.session_id = sid;
                    c.projcache_path = it->path();
                    c.log_path = find_matching_zstd_session(home, sid);
                    c.mtime = std::max(mt, c.log_path.empty() ? 0.0 : file_mtime_sec(c.log_path));
                    c.ws_match = ws_match;
                    c.active = active;
                    by_id[sid] = candidates.size();
                    candidates.push_back(std::move(c));
                }
            }
            ec.clear();
            it.increment(ec);
        }
    }
    for (auto mit = projcache_meta_cache_.begin(); mit != projcache_meta_cache_.end();) {
        if (!seen_cache_paths.contains(mit->first)) mit = projcache_meta_cache_.erase(mit);
        else ++mit;
    }

    if (candidates.empty()) {
        if (!session_id_.empty()) reset_session_state();
        return;
    }

    std::sort(candidates.begin(), candidates.end(), [](const SessionCandidate& a, const SessionCandidate& b) {
        if (a.ws_match != b.ws_match) return a.ws_match > b.ws_match;
        if (a.active != b.active) return a.active > b.active;
        return a.mtime > b.mtime;
    });

    const auto& best = candidates.front();
    const std::string best_log = best.log_path.empty() ? std::string{} : path_text(best.log_path);
    const std::string best_cache = best.projcache_path.empty() ? std::string{} : path_text(best.projcache_path);

    if (best.session_id != session_id_) {
        reset_session_state();
        session_id_ = best.session_id;
    }
    log_path_ = best_log;
    projcache_path_ = best_cache;
    session_path_ = !log_path_.empty() ? log_path_ : projcache_path_;
}

void DeepSeekMonitor::apply_activity_state(bool open_turn, std::int64_t turn_num,
                                           bool pending_calls, bool active_question,
                                           bool retry, double event_time, double now) {
    if (prev_turn_initialized_ && !open_turn && turn_num > last_turn_) {
        turn_completed_ = true;
        ++completion_serial_;
        completion_observed_at_ = now;
    } else if (open_turn) {
        turn_completed_ = false;
    }

    turn_open_ = open_turn;
    last_turn_ = std::max(last_turn_, turn_num);
    prev_turn_initialized_ = true;
    has_pending_calls_ = pending_calls;
    has_active_question_ = active_question;
    has_retry_ = retry;
    if (event_time > last_event_time_) last_event_time_ = event_time;

    if (has_active_question_) {
        activity_ = PetState::NOTIFY;
    } else if (turn_open_ && has_pending_calls_) {
        activity_ = PetState::WORKING;
    } else if (turn_open_) {
        activity_ = PetState::THINKING;
    } else if (turn_completed_) {
        activity_ = PetState::TASK_COMPLETE;
    } else {
        activity_ = PetState::IDLE;
    }
}

bool DeepSeekMonitor::read_session_log(double now) {
    if (log_path_.empty()) return false;
    const fs::path lp = utf8_to_path(log_path_);
    const auto [mt, sz] = file_stat_pair(lp);
    if (mt <= 0.0 || sz == 0) return false;
    if (mt == last_log_mtime_ && sz == last_log_size_) return parsed_from_log_;

    std::string raw = read_text_file(lp);
    if (raw.empty()) return false;

    std::string decoded;
    const bool is_zstd = lower_ascii(log_path_).ends_with(".zstd");
    if (is_zstd) {
        if (!decompress_zstd_bytes(raw.data(), raw.size(), decoded)) {
            return false;
        }
    } else {
        decoded = std::move(raw);
    }

    last_log_mtime_ = mt;
    last_log_size_ = sz;

    const auto parsed = parse_session_jsonl(decoded);
    if (!parsed.parsed_any) return false;

    parsed_from_log_ = true;
    if (!parsed.cwd.empty()) cwd_ = parsed.cwd;
    const double model_ts = std::max(parsed.last_model_time, mt);
    if (!parsed.model.empty() && model_ts >= last_model_event_time_) {
        raw_model_ = parsed.model;
        last_model_event_time_ = model_ts;
    } else if (raw_model_.empty() && !settings_model_.empty()) {
        raw_model_ = settings_model_;
    }

    apply_activity_state(parsed.turn_open, parsed.last_turn,
                         parsed.pending_calls > 0, parsed.active_question,
                         false, std::max(parsed.last_event_time, mt), now);
    zstd_newer_than_cache_ = false;
    return true;
}

void DeepSeekMonitor::read_projcache(double now) {
    if (projcache_path_.empty()) return;
    const fs::path cache_p = utf8_to_path(projcache_path_);
    const auto [mt, sz] = file_stat_pair(cache_p);
    if (mt <= 0.0) return;

    if (!log_path_.empty() && !parsed_from_log_) {
        zstd_newer_than_cache_ = file_mtime_sec(utf8_to_path(log_path_)) > mt + 0.5;
    }

    if (mt == last_cache_mtime_ && sz == last_cache_size_) return;
    last_cache_mtime_ = mt;
    last_cache_size_ = sz;

    std::ifstream f(cache_p, std::ios::binary);
    if (!f) return;
    auto parsed = nlohmann::json::parse(f, nullptr, false);
    if (!parsed.is_object() || !parsed.contains("record") || !parsed["record"].is_object()) return;

    const auto& rec = parsed["record"];
    if (rec.contains("identity") && rec["identity"].is_object()) {
        const std::string id_cwd = json_str(rec["identity"], "cwd");
        if (!id_cwd.empty()) cwd_ = id_cwd;
    }

    std::string model_from_session;
    bool open_turn = false;
    std::int64_t turn_num = last_turn_;
    bool pending_calls = false;
    bool active_question = false;
    bool retry = false;

    if (rec.contains("rows") && rec["rows"].is_object()) {
        const auto& rows = rec["rows"];

        if (rows.contains("workingDirectory") && rows["workingDirectory"].is_object()) {
            const std::string wd = json_str(rows["workingDirectory"], "val");
            if (!wd.empty()) cwd_ = wd;
        }

        if (rows.contains("modelSelection") && rows["modelSelection"].is_object() &&
            rows["modelSelection"].contains("val") && rows["modelSelection"]["val"].is_object()) {
            const auto& ms = rows["modelSelection"]["val"];
            if (auto pending = ms.find("pending"); pending != ms.end() && pending->is_object()) {
                model_from_session = json_str(*pending, "model");
            }
            if (model_from_session.empty()) {
                if (auto used = ms.find("lastUsed"); used != ms.end() && used->is_object()) {
                    model_from_session = json_str(*used, "model");
                }
            }
        }

        if (rows.contains("turnBoundary") && rows["turnBoundary"].is_object() &&
            rows["turnBoundary"].contains("val") && rows["turnBoundary"]["val"].is_object()) {
            const auto& tb = rows["turnBoundary"]["val"];
            if (auto seq = tb.find("openTurnStartSeq"); seq != tb.end() && !seq->is_null()) {
                open_turn = true;
            }
            if (auto lt = tb.find("lastTurn"); lt != tb.end() && lt->is_number_integer()) {
                turn_num = lt->get<std::int64_t>();
            }
        }

        if (rows.contains("sessionStats") && rows["sessionStats"].is_object() &&
            rows["sessionStats"].contains("val") && rows["sessionStats"]["val"].is_object()) {
            const auto& st = rows["sessionStats"]["val"];
            if (auto pc = st.find("pendingCalls"); pc != st.end() && pc->is_object() && !pc->empty()) {
                pending_calls = true;
            }
        }

        if (rows.contains("userQuestions") && rows["userQuestions"].is_object() &&
            rows["userQuestions"].contains("val") && rows["userQuestions"]["val"].is_object()) {
            const auto& uq = rows["userQuestions"]["val"];
            if (uq.contains("questions") && uq["questions"].is_object()) {
                const auto& qs = uq["questions"];
                if (auto act = qs.find("active"); act != qs.end() && act->is_array() && !act->empty()) {
                    active_question = true;
                }
            }
        }

        if (rows.contains("llmRetry") && rows["llmRetry"].is_object() &&
            rows["llmRetry"].contains("val") && rows["llmRetry"]["val"].is_object() &&
            !rows["llmRetry"]["val"].empty()) {
            retry = true;
        }
    }

    // Do not let a stale write-behind projcache overwrite a newer model/state decoded live from session.v4.jsonl.zstd.
    if (parsed_from_log_ && last_log_mtime_ > mt) {
        if (active_question) {
            has_active_question_ = true;
            activity_ = PetState::NOTIFY;
        }
        return;
    }

    if (!model_from_session.empty() && mt >= last_model_event_time_) {
        raw_model_ = model_from_session;
        last_model_event_time_ = mt;
    } else if (raw_model_.empty() && !settings_model_.empty()) {
        raw_model_ = settings_model_;
    }

    apply_activity_state(open_turn, turn_num, pending_calls, active_question, retry, mt, now);
}

void DeepSeekMonitor::poll(const std::string& workspace_hint) {
    const double now = now_sec();
    read_settings(now);

    if (now >= next_discovery_ || (log_path_.empty() && projcache_path_.empty())) {
        next_discovery_ = now + 1.5;
        discover_session(workspace_hint);
    }

    // Fast path: read append-only session.v4.jsonl[.zstd] directly so model switches reflect within ~250ms.
    read_session_log(now);
    read_projcache(now);

    if (raw_model_.empty() && !settings_model_.empty()) {
        raw_model_ = settings_model_;
    }
}

PetState DeepSeekMonitor::display_activity() const {
    if (activity_ == PetState::TASK_COMPLETE && completion_observed_at_ > 0.0 &&
        (now_sec() - completion_observed_at_) > 6.0) {
        return PetState::IDLE;
    }
    return activity_;
}

SessionInfo DeepSeekMonitor::session() const {
    SessionInfo info;
    info.id = session_id_;
    info.model = raw_model_;
    info.cwd = cwd_;
    info.path = utf8_path(session_path_);
    info.source = SessionSource::DEEPSEEK_HARNESS;
    info.last_event_time = last_event_time_;
    info.completion_serial = completion_serial_;

    if (projcache_path_.empty() && log_path_.empty() && settings_model_.empty()) {
        info.state = TaskState::UNKNOWN;
        info.sprite = PetState::IDLE;
        info.reason = "no_dsh_session";
        return info;
    }

    if (has_active_question_) {
        info.state = TaskState::WAITING_APPROVAL;
        info.sprite = PetState::NOTIFY;
        info.reason = "dsh_user_question";
    } else if (turn_open_ && has_pending_calls_) {
        info.state = TaskState::TOOL_CALL;
        info.sprite = PetState::WORKING;
        info.reason = parsed_from_log_ ? "zstd_tool_call" : "projcache_pending_tool";
    } else if (turn_open_) {
        info.state = TaskState::THINKING;
        info.sprite = PetState::THINKING;
        info.reason = has_retry_ ? "projcache_retry" : (parsed_from_log_ ? "zstd_open_turn" : "projcache_open_turn");
    } else if (turn_completed_) {
        info.state = TaskState::COMPLETED;
        info.sprite = display_activity();
        info.reason = parsed_from_log_ ? "zstd_turn_completed" : "projcache_turn_completed";
    } else {
        info.state = TaskState::IDLE;
        info.sprite = PetState::IDLE;
        info.reason = (projcache_path_.empty() && log_path_.empty())
            ? "settings_only"
            : (parsed_from_log_ ? "zstd_idle" : (zstd_newer_than_cache_ ? "projcache_lagging_zstd" : "projcache_idle"));
    }
    return info;
}

nlohmann::json DeepSeekMonitor::get_rate_limits() const {
    return {
        {"source", "deepseek"},
        {"status", "unavailable"}
    };
}

} // namespace aigirl
