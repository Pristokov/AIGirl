// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "session_manager.hpp"
#include "codex_event.hpp"
#include "platform.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cwctype>
#include <utility>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sqlite3.h>
#include <thread>
#include <tuple>
#ifdef _WIN32
#include <cstddef>
#include <windows.h>
#elif defined(__APPLE__)
#include <fcntl.h>
#include <sys/event.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#else
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace aigirl {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using nlohmann::json;
using namespace std::chrono_literals;

fs::path absolute_path(const fs::path& path) {
    std::error_code ec;
    const auto full = fs::absolute(path, ec);
    auto norm = (ec ? path : full).lexically_normal();
    while (norm.filename().empty() && norm.has_relative_path()) norm = norm.parent_path();
    return norm;
}

fs::path env_path(const char* name) {
    const auto* value = std::getenv(name);
    return value && *value ? utf8_path(value) : fs::path{};
}

fs::path locate_home() {
    auto root = env_path("CODEX_HOME");
    if (root.empty()) {
        const auto home = user_home_dir();
        if (!home.empty()) root = utf8_path(home);
        root /= ".codex";
    }
    return absolute_path(root);
}

fs::path pinned_file() {
    auto path = env_path("CODEXGIRL_SESSION_FILE");
    if (path.empty()) path = env_path("AIGIRL_CODEX_SESSION_FILE");
    return path.empty() ? path : absolute_path(path);
}

bool is_rollout(const fs::path& path) {
    return path.extension() == ".jsonl" && path_text(path.filename()).starts_with("rollout-");
}

bool beneath(const fs::path& path, const fs::path& root) {
    return std::mismatch(root.begin(), root.end(), path.begin(), path.end()).first == root.end();
}

bool regular(const fs::path& path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec);
}

bool directory(const fs::path& path) {
    std::error_code ec;
    return fs::is_directory(path, ec);
}

bool workspace_matches(std::string_view left, std::string_view right) {
    if (left.empty() || right.empty()) return false;
    auto a = utf8_path(left).lexically_normal();
    auto b = utf8_path(right).lexically_normal();
#ifdef _WIN32
    auto lower = [](fs::path path) {
        auto value = path.native();
        std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) { return std::towlower(ch); });
        return fs::path(value);
    };
    a = lower(a);
    b = lower(b);
#endif
    if (a.filename().empty() && a.has_relative_path()) a = a.parent_path();
    if (b.filename().empty() && b.has_relative_path()) b = b.parent_path();
    return beneath(a, b) || beneath(b, a);
}

struct FileStamp {
#ifdef _WIN32
    std::uint64_t write_time{};
#else
    fs::file_time_type modified{};
#endif
    std::uintmax_t size{};
    bool exists{};
    bool operator==(const FileStamp&) const = default;
};

FileStamp stamp(const fs::path& path) {
    if (path.empty()) return {};
#ifdef _WIN32
    // Query attributes directly from an open handle so NTFS reports live size/mtime
    // even while ChatGPT Desktop / codex.exe keep WAL or rollout files open for writing.
    HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return {};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(handle, &info) != FALSE;
    CloseHandle(handle);
    if (!ok) return {};
    const std::uint64_t wt = (static_cast<std::uint64_t>(info.ftLastWriteTime.dwHighDateTime) << 32) |
                             static_cast<std::uint64_t>(info.ftLastWriteTime.dwLowDateTime);
    const std::uint64_t sz = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) |
                             static_cast<std::uint64_t>(info.nFileSizeLow);
    return {wt, sz, true};
#else
    std::error_code ec;
    const auto modified = fs::last_write_time(path, ec);
    if (ec) return {};
    const auto size = fs::file_size(path, ec);
    if (ec) return {};
    return {modified, size, true};
#endif
}

std::string file_id(const fs::path& path) {
#ifdef _WIN32
    HANDLE handle = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return {};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(handle, &info) != FALSE;
    CloseHandle(handle);
    if (!ok) return {};
    return std::to_string(info.dwVolumeSerialNumber) + ":" +
           std::to_string(info.nFileIndexHigh) + ":" + std::to_string(info.nFileIndexLow);
#else
    struct stat st{};
    if (::stat(path_text(path).c_str(), &st) != 0) return {};
    return std::to_string(static_cast<unsigned long long>(st.st_dev)) + ":" +
           std::to_string(static_cast<unsigned long long>(st.st_ino));
#endif
}

struct Cursor {
    SessionInfo info;
    StateEngine engine;
    std::uintmax_t offset{};
    std::uint64_t boundary_hash{};
    std::string identity;
    std::string partial;
    FileStamp observed;
    bool dropping{}, replay{true};
};

std::uint64_t boundary_hash(std::istream& stream, std::uintmax_t offset) {
    char sample[128];
    const auto count = static_cast<std::streamsize>(std::min<std::uintmax_t>(sizeof(sample), offset));
    stream.clear();
    stream.seekg(static_cast<std::streamoff>(offset - count));
    if (!stream.read(sample, count)) return 0;
    std::uint64_t hash = 14695981039346656037ULL;
    for (std::streamsize i = 0; i < count; ++i) {
        hash ^= static_cast<unsigned char>(sample[i]);
        hash *= 1099511628211ULL;
    }
    return hash;
}

struct StoredThread {
    SessionInfo info;
    double metadata_time{};
};

struct StoredTurn {
    std::string id;
    TaskState state{TaskState::UNKNOWN};
    double started{}, ended{};
};

struct DesktopRoute {
    enum class Kind { NONE, HOME, LOCAL, CHAT_OR_WORK, WORK };
    Kind kind{Kind::NONE};
    std::string thread_id;
};

struct DesktopGlobalState {
    DesktopRoute route;
    std::string home_mode;
    std::string local_model;
    std::string local_effort;
    std::string chat_model;
    std::string chat_effort;
    std::string work_model;
    std::string work_effort;
    std::map<std::string, bool> sidebar_is_task;
};

struct CatalogChatThread {
    std::string id;
    std::string conversation_origin;
    int async_status{};
    double created_at{};
    double updated_at{};
    double recency_at{};
};

struct ChatTurnTracker {
    bool active{};
    double started_at{};
    double completed_at{};
    std::uint64_t completion_serial{};
};

std::string lower_ascii_copy(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return out;
}

bool is_async_status_active(int status) {
    return status == 3 || status == 5 || status == 6 || status == 7;
}

bool is_thinking_chat_model(std::string_view model) {
    return lower_ascii_copy(model).find("thinking") != std::string::npos;
}

std::string strip_route_query_hash(std::string_view route) {
    const auto end = route.find_first_of("?#");
    return std::string(end == std::string_view::npos ? route : route.substr(0, end));
}

std::string next_path_segment(std::string_view path, std::size_t start) {
    if (start >= path.size()) return {};
    const auto slash = path.find('/', start);
    return std::string(slash == std::string_view::npos ? path.substr(start) : path.substr(start, slash - start));
}

DesktopRoute parse_desktop_route(const json& value) {
    DesktopRoute parsed;
    std::string raw_route;
    std::string sidebar_area;
    if (value.is_string()) {
        raw_route = value.get<std::string>();
    } else if (value.is_object()) {
        raw_route = json_string(value, "route");
        if (const auto row = value.find("row"); row != value.end() && row->is_object()) {
            sidebar_area = lower_ascii_copy(json_string(*row, "sidebarArea"));
        }
    }
    const auto path = strip_route_query_hash(raw_route);
    if (path.empty() || path == "/" || sidebar_area == "home") {
        if (path == "/" || sidebar_area == "home") parsed.kind = DesktopRoute::Kind::HOME;
        return parsed;
    }
    if (path.starts_with("/local/")) {
        parsed.thread_id = next_path_segment(path, 7);
        if (!parsed.thread_id.empty()) parsed.kind = DesktopRoute::Kind::LOCAL;
    } else if (path.starts_with("/work/")) {
        parsed.thread_id = next_path_segment(path, 6);
        if (!parsed.thread_id.empty()) parsed.kind = DesktopRoute::Kind::WORK;
    } else if (path.starts_with("/c/")) {
        parsed.thread_id = next_path_segment(path, 3);
        if (!parsed.thread_id.empty()) parsed.kind = DesktopRoute::Kind::CHAT_OR_WORK;
    } else if (path.starts_with("/g/")) {
        const auto pos = path.find("/c/", 3);
        if (pos != std::string::npos) {
            parsed.thread_id = next_path_segment(path, pos + 3);
            if (!parsed.thread_id.empty()) parsed.kind = DesktopRoute::Kind::CHAT_OR_WORK;
        }
    }
    return parsed;
}

std::string normalize_work_version_id(std::string value) {
    const auto lowered = lower_ascii_copy(value);
    if (lowered.empty() || lowered == "latest" || lowered == "auto") return {};
    std::string slug;
    slug.reserve(lowered.size() + 4);
    if (std::isdigit(static_cast<unsigned char>(lowered.front()))) slug = "gpt-";
    for (char ch : lowered) {
        if (ch == ' ' || ch == '_') {
            if (!slug.empty() && slug.back() != '-') slug.push_back('-');
        } else {
            slug.push_back(ch);
        }
    }
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    return slug;
}

using Database = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

Database open_db(const fs::path& path) {
    sqlite3* db = nullptr;
    const int status = sqlite3_open_v2(path_text(path).c_str(), &db,
                                       SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr);
    Database connection(db, sqlite3_close);
    if (status != SQLITE_OK) {
        connection.reset();
    } else if (connection) {
        sqlite3_busy_timeout(connection.get(), 100);
    }
    return connection;
}

Statement prepare(sqlite3* db, const std::string& sql) {
    sqlite3_stmt* statement = nullptr;
    sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr);
    return Statement(statement, sqlite3_finalize);
}

std::string column(sqlite3_stmt* statement, int index) {
    const auto* text = sqlite3_column_text(statement, index);
    return text ? reinterpret_cast<const char*>(text) : "";
}

TaskState stored_state(std::string_view status) {
    if (status == "inProgress") return TaskState::WORKING;
    if (status == "completed") return TaskState::COMPLETED;
    if (status == "interrupted") return TaskState::INTERRUPTED;
    if (status == "failed") return TaskState::ERROR;
    return TaskState::UNKNOWN;
}

void apply_stored_turn(SessionInfo& info, const StoredTurn& turn) {
    if (turn.state == TaskState::UNKNOWN) return;
    if (!info.turn_id.empty() && turn.id != info.turn_id) return;
    if (info.has_rollout && (info.state != TaskState::UNKNOWN && info.state != TaskState::IDLE) &&
        (task_is_active(turn.state) || (turn.state == TaskState::COMPLETED &&
            (info.state == TaskState::ERROR || info.state == TaskState::INTERRUPTED)))) return;
    if (info.state == turn.state && info.turn_id == turn.id) return;
    info.turn_id = turn.id;
    info.state = turn.state;
    info.sprite = task_is_active(turn.state) ? PetState::WORKING : PetState::IDLE;
    info.turn_started_at = turn.started;
    info.last_event_time = std::max(info.last_event_time, std::max(turn.started, turn.ended));
    info.reason = info.last_event = "thread_history.thread_turns";
}

std::pair<int, std::string> database_name(std::string name) {
    if (!name.ends_with(".sqlite")) return {};
    const auto separator = name.rfind('_');
    if (separator == std::string::npos) return {};
    auto family = name.substr(0, separator);
    if (family != "state" && family != "thread_history") return {};
    const auto digits = name.substr(separator + 1, name.size() - separator - 8);
    if (digits.empty() || digits.size() > 5 || digits.find_first_not_of("0123456789") != std::string::npos) return {};
    return {std::stoi(digits), family};
}

bool is_sqlite_watch_target(const fs::path& path, const fs::path& home) {
    const auto name = path_text(path.filename());
    if (path.parent_path() == home) {
        if (name == ".codex-global-state.sqlite" || name == ".codex-global-state.sqlite-wal") return true;
        std::string base = name;
        if (base.ends_with("-wal")) base.erase(base.size() - 4);
        if (!database_name(base).second.empty()) return true;
    } else if (path.parent_path() == home / "sqlite") {
        if (name == "codex.db" || name == "codex.db-wal") return true;
    }
    return false;
}

bool is_cli_selection_watch_target(const fs::path& path, const fs::path& home) {
    const auto name = path_text(path.filename());
    if (path.parent_path() == home && name == "config.toml") return true;
    if (path.parent_path() == home / "log" / "tui" && path.extension() == ".log") return true;
    return false;
}

struct CliModelSelection {
    std::string model;
    std::string effort;
    double timestamp{};
    bool from_tui_log{};
    bool live_change{};
    fs::path source_path;
    bool operator==(const CliModelSelection&) const = default;
};

double file_time_to_epoch(fs::file_time_type ft) {
    using namespace std::chrono;
    const auto sys = time_point_cast<nanoseconds>(
        ft - fs::file_time_type::clock::now() + system_clock::now());
    return duration<double>(sys.time_since_epoch()).count();
}

std::string_view trim_ascii(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    return text;
}

std::string parse_toml_string_value(std::string_view raw) {
    raw = trim_ascii(raw);
    if (raw.size() < 2) return {};
    const char quote = raw.front();
    if (quote != '"' && quote != '\'') return {};
    std::string out;
    out.reserve(raw.size() - 2);
    for (std::size_t i = 1; i < raw.size(); ++i) {
        const char ch = raw[i];
        if (quote == '"' && ch == '\\' && i + 1 < raw.size()) {
            const char next = raw[++i];
            if (next == '"' || next == '\\') out.push_back(next);
            else {
                out.push_back('\\');
                out.push_back(next);
            }
            continue;
        }
        if (ch == quote) return out;
        out.push_back(ch);
    }
    return {};
}

CliModelSelection parse_codex_config_file(const fs::path& path) {
    CliModelSelection sel;
    std::ifstream in(path, std::ios::binary);
    if (!in) return sel;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto trimmed = trim_ascii(line);
        if (trimmed.empty() || trimmed.front() == '#') continue;
        if (trimmed.front() == '[') break;
        const auto eq = trimmed.find('=');
        if (eq == std::string_view::npos) continue;
        const auto key = trim_ascii(trimmed.substr(0, eq));
        const auto val = trimmed.substr(eq + 1);
        if (key == "model") sel.model = parse_toml_string_value(val);
        else if (key == "model_reasoning_effort") sel.effort = parse_toml_string_value(val);
    }
    if (!sel.model.empty()) {
        std::error_code ec;
        const auto mt = fs::last_write_time(path, ec);
        sel.timestamp = ec ? epoch_now() : file_time_to_epoch(mt);
        sel.source_path = path;
    } else {
        sel.effort.clear();
    }
    return sel;
}

CliModelSelection parse_tui_log_selection(const fs::path& path, const FileStamp& st) {
    CliModelSelection latest;
    constexpr std::uintmax_t kTailWindow = 256 * 1024;
    if (!st.exists || st.size == 0) return latest;
    std::ifstream in(path, std::ios::binary);
    if (!in) return latest;
    const std::uintmax_t start = st.size > kTailWindow ? (st.size - kTailWindow) : 0;
    if (start > 0) in.seekg(static_cast<std::streamoff>(start));
    std::string line;
    if (start > 0) std::getline(in, line);
    constexpr std::string_view kModelMarker = "Selected model:";
    constexpr std::string_view kEffortMarker = "Selected effort:";
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto marker_pos = line.find(kModelMarker);
        if (marker_pos == std::string::npos) continue;
        const auto ws_pos = line.find_first_of(" \t");
        if (ws_pos == std::string::npos || ws_pos >= marker_pos) continue;
        const double ts = parse_iso_timestamp(std::string_view(line).substr(0, ws_pos));
        if (ts <= 0.0 || ts < latest.timestamp) continue;
        std::string_view rest = std::string_view(line).substr(marker_pos + kModelMarker.size());
        const auto comma = rest.find(',');
        const auto model = trim_ascii(rest.substr(0, comma));
        if (model.empty()) continue;
        std::string_view effort;
        if (comma != std::string_view::npos) {
            const auto after = rest.substr(comma + 1);
            const auto eff_pos = after.find(kEffortMarker);
            if (eff_pos != std::string_view::npos) {
                const auto eff_rest = after.substr(eff_pos + kEffortMarker.size());
                effort = trim_ascii(eff_rest.substr(0, eff_rest.find(',')));
            }
        }
        latest.model.assign(model.begin(), model.end());
        latest.effort.assign(effort.begin(), effort.end());
        latest.timestamp = ts;
        latest.from_tui_log = true;
        latest.source_path = path;
    }
    return latest;
}

} // namespace

struct SessionManager::Impl {
    const fs::path home;
    const fs::path pinned;
    const fs::path root;
    const bool background;
#if defined(__linux__)
    int inotify_fd{-1};
    int wake_fd{-1};
    std::map<fs::path, int> watch_by_dir;
    std::map<int, fs::path> dir_by_watch;
#elif defined(__APPLE__)
    int kq_fd{-1};
    int wake_pipe[2]{-1, -1};
    std::map<fs::path, int> watch_by_dir;
    std::map<int, fs::path> dir_by_watch;
#elif defined(_WIN32)
    HANDLE win_dir_handle{INVALID_HANDLE_VALUE};
    HANDLE win_dir_event{nullptr};
    HANDLE win_wake_event{nullptr};
    OVERLAPPED win_overlapped{};
    bool win_watch_pending{false};
    alignas(DWORD) unsigned char win_notify_buf[16384]{};
    fs::path win_watch_root;
#endif
    std::atomic<bool> stop_requested{false};
    std::atomic<bool> active_hint{true};
    std::mutex sleep_mutex;
    std::condition_variable sleep_cv;
    std::map<fs::path, Cursor> cursors;
    std::map<std::string, StoredThread> stored;
    std::map<std::string, StoredTurn> turns;
    DesktopGlobalState global_state;
    std::map<std::string, CatalogChatThread> catalog_chats;
    std::map<std::string, double> active_chat_turns;
    std::map<std::string, ChatTurnTracker> chat_turn_trackers;
    bool catalog_initialized{};
    std::set<fs::path> dirty, forced_resets, new_dirs;
    std::set<std::string> errors;
    std::mutex incoming_mutex;
    std::vector<std::pair<std::string, SessionEvent>> incoming;
    fs::path state_db, history_db, global_state_db, catalog_db;
    std::pair<FileStamp, FileStamp> state_stamp, history_stamp, global_state_stamp, catalog_stamp;
    bool state_loaded{}, history_loaded{}, global_state_loaded{}, catalog_loaded{};
    fs::path config_file, tui_log_dir;
    FileStamp config_stamp;
    bool config_initialized{};
    bool cli_selection_dirty{true};
    Clock::time_point next_tui_dir_scan{};
    std::vector<fs::path> known_tui_logs;
    CliModelSelection cli_config_selection;
    std::map<fs::path, std::pair<FileStamp, CliModelSelection>> tui_log_cache;
    CliModelSelection tui_log_selection;
    nlohmann::json rate_limits = json::object();
    double limits_time{};
    bool limits_primed{};
    Clock::time_point next_reconcile{}, next_database{};
    mutable std::mutex inventory_mutex;
    std::shared_ptr<const SessionInventory> inventory{
        std::make_shared<const SessionInventory>()};
    std::thread worker;

    explicit Impl(bool async, fs::path home_override)
        : home(home_override.empty() ? locate_home() : absolute_path(home_override)),
          pinned(home_override.empty() ? pinned_file() : fs::path{}),
          root(home / "sessions"),
          background(async),
          config_file(home / "config.toml"),
          tui_log_dir(home / "log" / "tui") {
#if defined(__linux__)
        inotify_fd = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        wake_fd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
#elif defined(__APPLE__)
        kq_fd = ::kqueue();
        if (kq_fd >= 0) set_fd_cloexec(kq_fd);
        if (kq_fd >= 0 && create_pipe_cloexec(wake_pipe, true)) {
            struct kevent ev{};
            EV_SET(&ev, static_cast<uintptr_t>(wake_pipe[0]), EVFILT_READ, EV_ADD | EV_CLEAR, 0, 0, nullptr);
            ::kevent(kq_fd, &ev, 1, nullptr, 0, nullptr);
        }
#elif defined(_WIN32)
        win_wake_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        win_dir_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
#endif
        if (!background) return;
        worker = std::thread([this] {
            refresh();
            while (!stop_requested.load()) {
                const bool is_active = active_hint.load(std::memory_order_relaxed);
                const int base_wait_ms = is_active ? 250 : 2000;
#if defined(__linux__)
                if (inotify_fd >= 0 && wake_fd >= 0) {
                    struct pollfd fds[2] = {
                        {inotify_fd, POLLIN, 0},
                        {wake_fd, POLLIN, 0}
                    };
                    int timeout_ms = dirty.empty() ? base_wait_ms : 5;
                    const auto now = Clock::now();
                    for (const auto deadline : {next_database, next_reconcile}) {
                        if (deadline != Clock::time_point{} && deadline > now) {
                            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                            timeout_ms = std::min(timeout_ms, std::clamp(static_cast<int>(rem) + 2, 5, base_wait_ms));
                        }
                    }
                    ::poll(fds, 2, timeout_ms);
                    if (stop_requested.load()) break;
                    if (fds[1].revents & POLLIN) {
                        std::uint64_t drained = 0;
                        while (::read(wake_fd, &drained, sizeof(drained)) > 0) {}
                    }
                    drain_inotify();
                } else {
                    std::unique_lock lock(sleep_mutex);
                    sleep_cv.wait_for(lock, std::chrono::milliseconds(base_wait_ms),
                                      [this] { return stop_requested.load(); });
                    if (stop_requested.load()) break;
                }
#elif defined(__APPLE__)
                if (kq_fd >= 0 && wake_pipe[0] >= 0) {
                    int timeout_ms = dirty.empty() ? base_wait_ms : 5;
                    const auto now = Clock::now();
                    for (const auto deadline : {next_database, next_reconcile}) {
                        if (deadline != Clock::time_point{} && deadline > now) {
                            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                            timeout_ms = std::min(timeout_ms, std::clamp(static_cast<int>(rem) + 2, 5, base_wait_ms));
                        }
                    }
                    struct timespec ts{};
                    ts.tv_sec = timeout_ms / 1000;
                    ts.tv_nsec = (timeout_ms % 1000) * 1000000L;
                    struct kevent events[32];
                    const int n = ::kevent(kq_fd, nullptr, 0, events, 32, &ts);
                    if (stop_requested.load()) break;
                    if (n > 0) {
                        char drain_buf[64];
                        while (::read(wake_pipe[0], drain_buf, sizeof(drain_buf)) > 0) {}
                        handle_kqueue_events(events, n);
                    }
                } else {
                    std::unique_lock lock(sleep_mutex);
                    sleep_cv.wait_for(lock, std::chrono::milliseconds(base_wait_ms),
                                      [this] { return stop_requested.load(); });
                    if (stop_requested.load()) break;
                }
#elif defined(_WIN32)
                if (win_wake_event) {
                    DWORD timeout_ms = dirty.empty() ? static_cast<DWORD>(base_wait_ms) : 5;
                    const auto now = Clock::now();
                    for (const auto deadline : {next_database, next_reconcile}) {
                        if (deadline != Clock::time_point{} && deadline > now) {
                            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                            timeout_ms = std::min<DWORD>(timeout_ms,
                                static_cast<DWORD>(std::clamp(static_cast<int>(rem) + 2, 5, base_wait_ms)));
                        }
                    }
                    HANDLE handles[2] = {win_wake_event, win_dir_event};
                    const DWORD count = (win_watch_pending && win_dir_event) ? 2 : 1;
                    const DWORD wait = WaitForMultipleObjects(count, handles, FALSE, timeout_ms);
                    if (stop_requested.load()) break;
                    if (wait == WAIT_OBJECT_0) {
                        ResetEvent(win_wake_event);
                    }
                    if (count == 2 && wait == WAIT_OBJECT_0 + 1) {
                        drain_win_watch(true);
                    } else if (win_watch_pending && win_dir_event &&
                               WaitForSingleObject(win_dir_event, 0) == WAIT_OBJECT_0) {
                        drain_win_watch(false);
                    }
                } else {
                    std::unique_lock lock(sleep_mutex);
                    sleep_cv.wait_for(lock, std::chrono::milliseconds(base_wait_ms),
                                      [this] { return stop_requested.load(); });
                    if (stop_requested.load()) break;
                }
#else
                {
                    std::unique_lock lock(sleep_mutex);
                    sleep_cv.wait_for(lock, std::chrono::milliseconds(base_wait_ms),
                                      [this] { return stop_requested.load(); });
                    if (stop_requested.load()) break;
                }
#endif
                refresh();
            }
        });
    }

    void wake_worker() {
#if defined(__linux__)
        if (wake_fd >= 0) {
            const std::uint64_t one = 1;
            const auto ignored = ::write(wake_fd, &one, sizeof(one));
            (void)ignored;
        }
#elif defined(__APPLE__)
        if (wake_pipe[1] >= 0) {
            const char one = 1;
            const auto ignored = ::write(wake_pipe[1], &one, 1);
            (void)ignored;
        }
#elif defined(_WIN32)
        if (win_wake_event) SetEvent(win_wake_event);
#endif
        sleep_cv.notify_all();
    }

    ~Impl() {
        stop_requested.store(true);
#if defined(__linux__)
        if (wake_fd >= 0) {
            const std::uint64_t one = 1;
            const auto ignored = ::write(wake_fd, &one, sizeof(one));
            (void)ignored;
        }
#elif defined(__APPLE__)
        if (wake_pipe[1] >= 0) {
            const char one = 1;
            const auto ignored = ::write(wake_pipe[1], &one, 1);
            (void)ignored;
        }
#elif defined(_WIN32)
        if (win_wake_event) SetEvent(win_wake_event);
#endif
        sleep_cv.notify_all();
        if (worker.joinable()) worker.join();
#if defined(__linux__)
        if (inotify_fd >= 0) {
            for (const auto& [dir, wd] : watch_by_dir) ::inotify_rm_watch(inotify_fd, wd);
            ::close(inotify_fd);
            inotify_fd = -1;
        }
        if (wake_fd >= 0) {
            ::close(wake_fd);
            wake_fd = -1;
        }
#elif defined(__APPLE__)
        for (const auto& [dir, fd] : watch_by_dir) {
            if (fd >= 0) ::close(fd);
        }
        watch_by_dir.clear();
        dir_by_watch.clear();
        if (kq_fd >= 0) {
            ::close(kq_fd);
            kq_fd = -1;
        }
        if (wake_pipe[0] >= 0) { ::close(wake_pipe[0]); wake_pipe[0] = -1; }
        if (wake_pipe[1] >= 0) { ::close(wake_pipe[1]); wake_pipe[1] = -1; }
#elif defined(_WIN32)
        stop_win_watch();
        if (win_dir_event) { CloseHandle(win_dir_event); win_dir_event = nullptr; }
        if (win_wake_event) { CloseHandle(win_wake_event); win_wake_event = nullptr; }
#endif
    }

    void watch(const fs::path& dir) {
#if defined(__linux__)
        if (inotify_fd < 0 || watch_by_dir.contains(dir) || !directory(dir)) return;
        constexpr uint32_t mask = IN_MODIFY | IN_CLOSE_WRITE | IN_CREATE | IN_DELETE |
                                  IN_MOVED_TO | IN_MOVED_FROM | IN_ATTRIB |
                                  IN_DELETE_SELF | IN_MOVE_SELF;
        const int wd = ::inotify_add_watch(inotify_fd, path_text(dir).c_str(), mask);
        if (wd < 0) {
            errors.insert("filesystem_watch_failed");
            return;
        }
        watch_by_dir.emplace(dir, wd);
        dir_by_watch[wd] = dir;
#elif defined(__APPLE__)
        if (kq_fd < 0 || watch_by_dir.contains(dir) || (!directory(dir) && !regular(dir))) return;
        if (watch_by_dir.size() >= 256) return; // Keep open FD count well below macOS soft limits.
        const int fd = ::open(path_text(dir).c_str(), O_EVTONLY | O_CLOEXEC);
        if (fd < 0) return;
        struct kevent ev{};
        constexpr unsigned int fflags = NOTE_WRITE | NOTE_EXTEND | NOTE_ATTRIB | NOTE_DELETE | NOTE_RENAME | NOTE_REVOKE;
        EV_SET(&ev, static_cast<uintptr_t>(fd), EVFILT_VNODE, EV_ADD | EV_CLEAR, fflags, 0, nullptr);
        if (::kevent(kq_fd, &ev, 1, nullptr, 0, nullptr) != 0) {
            ::close(fd);
            return;
        }
        watch_by_dir.emplace(dir, fd);
        dir_by_watch[fd] = dir;
#else
        (void)dir;
#endif
    }

#ifdef __APPLE__
    void handle_kqueue_events(const struct kevent* events, int count) {
        for (int i = 0; i < count; ++i) {
            const auto& ev = events[i];
            if (ev.filter == EVFILT_READ && static_cast<int>(ev.ident) == wake_pipe[0]) {
                char drain[64];
                while (::read(wake_pipe[0], drain, sizeof(drain)) > 0) {}
                continue;
            }
            if (ev.filter != EVFILT_VNODE) continue;
            const int fd = static_cast<int>(ev.ident);
            const auto it = dir_by_watch.find(fd);
            if (it == dir_by_watch.end()) continue;
            const fs::path target = it->second;
            const bool removed_or_renamed = (ev.fflags & (NOTE_DELETE | NOTE_RENAME | NOTE_REVOKE)) != 0;
            if (removed_or_renamed) {
                watch_by_dir.erase(target);
                dir_by_watch.erase(it);
                ::close(fd);
                next_reconcile = {};
            }
            if (target == home || target == home / "sqlite" || target == home / "log" || target == tui_log_dir) {
                const auto soon = Clock::now() + 40ms;
                if (next_database > soon) next_database = soon;
                cli_selection_dirty = true;
                next_reconcile = {};
            } else if (!pinned.empty() && (target == pinned || target == pinned.parent_path())) {
                dirty.insert(pinned);
                if (removed_or_renamed && target == pinned) forced_resets.insert(pinned);
            } else if (pinned.empty() && is_cli_selection_watch_target(target, home)) {
                const auto soon = Clock::now() + 40ms;
                if (next_database > soon) next_database = soon;
                cli_selection_dirty = true;
                if (removed_or_renamed) next_reconcile = {};
            } else if (pinned.empty() && is_sqlite_watch_target(target, home)) {
                const auto soon = Clock::now() + 40ms;
                if (next_database > soon) next_database = soon;
                if (removed_or_renamed) next_reconcile = {};
            } else if (pinned.empty() && is_rollout(target) && beneath(target, root)) {
                dirty.insert(target);
                if (removed_or_renamed) {
                    forced_resets.insert(target);
                    next_reconcile = {};
                }
            } else if (pinned.empty() && (target == root || beneath(target, root))) {
                new_dirs.insert(target);
                next_reconcile = {};
            }
        }
    }
#endif

#ifdef _WIN32
    void stop_win_watch() {
        if (win_dir_handle != INVALID_HANDLE_VALUE) {
            if (win_watch_pending) {
                CancelIoEx(win_dir_handle, &win_overlapped);
                DWORD transferred = 0;
                GetOverlappedResult(win_dir_handle, &win_overlapped, &transferred, TRUE);
                win_watch_pending = false;
            }
            CloseHandle(win_dir_handle);
            win_dir_handle = INVALID_HANDLE_VALUE;
        }
        win_watch_root.clear();
    }

    void start_win_watch() {
        if (!win_dir_event) return;
        const fs::path target = !pinned.empty() ? pinned.parent_path() : home;
        if (target.empty() || !directory(target)) {
            stop_win_watch();
            return;
        }
        if (win_dir_handle == INVALID_HANDLE_VALUE || win_watch_root != target) {
            stop_win_watch();
            HANDLE h = CreateFileW(
                target.c_str(),
                FILE_LIST_DIRECTORY,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,
                OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
                nullptr);
            if (h == INVALID_HANDLE_VALUE) return;
            win_dir_handle = h;
            win_watch_root = target;
        }
        if (win_watch_pending) return;
        ResetEvent(win_dir_event);
        win_overlapped = {};
        win_overlapped.hEvent = win_dir_event;
        DWORD bytes = 0;
        const BOOL ok = ReadDirectoryChangesW(
            win_dir_handle,
            win_notify_buf,
            static_cast<DWORD>(sizeof(win_notify_buf)),
            pinned.empty() ? TRUE : FALSE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE,
            &bytes,
            &win_overlapped,
            nullptr);
        if (ok || GetLastError() == ERROR_IO_PENDING) {
            win_watch_pending = true;
        } else {
            stop_win_watch();
        }
    }

    void drain_win_watch(bool wait_result) {
        if (!win_watch_pending || win_dir_handle == INVALID_HANDLE_VALUE) return;
        DWORD transferred = 0;
        if (!GetOverlappedResult(win_dir_handle, &win_overlapped, &transferred, wait_result ? TRUE : FALSE)) {
            if (GetLastError() == ERROR_IO_INCOMPLETE) return;
            stop_win_watch();
            next_reconcile = {};
            return;
        }
        win_watch_pending = false;
        const auto soon = Clock::now() + 25ms;
        if (transferred == 0) {
            next_reconcile = {};
            if (next_database > soon) next_database = soon;
            start_win_watch();
            return;
        }
        DWORD offset = 0;
        while (offset + offsetof(FILE_NOTIFY_INFORMATION, FileName) <= transferred) {
            const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(win_notify_buf + offset);
            const DWORD max_name_bytes = transferred - offset -
                static_cast<DWORD>(offsetof(FILE_NOTIFY_INFORMATION, FileName));
            const DWORD name_bytes = std::min(info->FileNameLength, max_name_bytes);
            if (name_bytes >= sizeof(WCHAR)) {
                const fs::path rel(std::wstring(info->FileName, name_bytes / sizeof(WCHAR)));
                const fs::path full = (win_watch_root / rel).lexically_normal();
                const bool created = info->Action == FILE_ACTION_ADDED ||
                                     info->Action == FILE_ACTION_RENAMED_NEW_NAME;
                const bool removed = info->Action == FILE_ACTION_REMOVED ||
                                     info->Action == FILE_ACTION_RENAMED_OLD_NAME;
                const bool structure_changed = created || removed;
                const bool sqlite_target = pinned.empty() && is_sqlite_watch_target(full, home);
                const bool cli_target = pinned.empty() && is_cli_selection_watch_target(full, home);
                if (structure_changed && (full == home || full == root || full == home / "sqlite" ||
                    full == home / "log" || full == tui_log_dir ||
                    (!pinned.empty() && full == pinned.parent_path()))) {
                    next_reconcile = {};
                }
                if (sqlite_target || cli_target) {
                    if (next_database > soon) next_database = soon;
                    if (cli_target) cli_selection_dirty = true;
                    if (structure_changed && next_reconcile > soon) next_reconcile = soon;
                }
                if (full == pinned || cursors.contains(full) ||
                    (pinned.empty() && is_rollout(full) && beneath(full, root))) {
                    dirty.insert(full);
                    if (removed || info->Action == FILE_ACTION_RENAMED_NEW_NAME) forced_resets.insert(full);
                } else if (pinned.empty() && beneath(full, root)) {
                    if (created) new_dirs.insert(full);
                    if (removed) next_reconcile = {};
                }
            }
            if (info->NextEntryOffset == 0 || info->NextEntryOffset > transferred - offset) break;
            offset += info->NextEntryOffset;
        }
        start_win_watch();
    }
#endif

    void drain_inotify() {
#if defined(__linux__)
        if (inotify_fd < 0) return;
        alignas(struct inotify_event) char buf[8192];
        for (;;) {
            const ssize_t len = ::read(inotify_fd, buf, sizeof(buf));
            if (len <= 0) break;
            ssize_t offset = 0;
            while (offset < len) {
                const auto* ev = reinterpret_cast<const struct inotify_event*>(buf + offset);
                offset += static_cast<ssize_t>(sizeof(struct inotify_event) + ev->len);
                const auto it = dir_by_watch.find(ev->wd);
                if (it == dir_by_watch.end()) continue;
                const fs::path dir = it->second;
                if (ev->mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF)) {
                    watch_by_dir.erase(dir);
                    dir_by_watch.erase(it);
                    next_reconcile = {};
                    continue;
                }
                const fs::path path = (ev->len > 0 && ev->name[0] != '\0')
                    ? (dir / utf8_path(ev->name)).lexically_normal()
                    : dir;
                const bool created = (ev->mask & (IN_CREATE | IN_MOVED_TO)) != 0;
                const bool removed = (ev->mask & (IN_DELETE | IN_MOVED_FROM)) != 0;
                const bool structure_changed = created || removed;
                const bool sqlite_target = pinned.empty() && is_sqlite_watch_target(path, home);
                const bool cli_target = pinned.empty() && is_cli_selection_watch_target(path, home);
                if (structure_changed && (path == home || path == root || path == home / "sqlite" ||
                    path == home / "log" || path == tui_log_dir ||
                    (!pinned.empty() && path == pinned.parent_path()))) {
                    next_reconcile = {};
                }
                if (cli_target) {
                    const auto soon = Clock::now() + 40ms;
                    if (next_database > soon) next_database = soon;
                    cli_selection_dirty = true;
                    if (structure_changed && next_reconcile > soon) next_reconcile = soon;
                }
                if (sqlite_target) {
                    const auto name = path_text(path.filename());
                    const bool is_aux = name.ends_with("-journal") || name.ends_with("-wal") || name.ends_with("-shm");
                    if ((ev->mask & (IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE)) && !is_aux) {
                        next_reconcile = {};
                        next_database = {};
                    } else {
                        const auto soon = Clock::now() + 40ms;
                        if (next_database > soon) next_database = soon;
                        if (!is_aux && structure_changed && next_reconcile > soon) next_reconcile = soon;
                    }
                }
                if (path == pinned || cursors.contains(path) ||
                    (pinned.empty() && is_rollout(path) && beneath(path, root))) {
                    dirty.insert(path);
                    if (removed || (ev->mask & IN_MOVED_TO)) forced_resets.insert(path);
                } else if (pinned.empty() && beneath(path, root)) {
                    if (created) new_dirs.insert(path);
                    if (removed) next_reconcile = {};
                }
            }
        }
#elif defined(__APPLE__)
        if (kq_fd < 0) return;
        struct timespec zero{0, 0};
        struct kevent events[32];
        const int n = ::kevent(kq_fd, nullptr, 0, events, 32, &zero);
        if (n > 0) handle_kqueue_events(events, n);
#endif
    }

    void scan(const fs::path& dir, std::vector<std::pair<fs::file_time_type, fs::path>>* collected = nullptr) {
        std::error_code type_error;
        if (dir == root ? !directory(dir) : !fs::is_directory(fs::symlink_status(dir, type_error))) return;
        watch(dir);
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            const auto path = it->path();
            std::error_code entry_error;
            const auto status = it->symlink_status(entry_error);
            if (fs::is_directory(status)) scan(path, collected);
            else if (fs::is_regular_file(status) && is_rollout(path)) {
                if (!background) {
                    dirty.insert(path);
                } else if (!cursors.contains(path)) {
                    if (collected) {
                        std::error_code mt_ec;
                        const auto mt = it->last_write_time(mt_ec);
                        collected->emplace_back(mt_ec ? fs::file_time_type::min() : mt, path);
                    } else {
                        dirty.insert(path);
                    }
                }
#ifdef __APPLE__
                watch(path);
#endif
            }
        }
        if (ec) errors.insert("sessions_directory_read_failed");
    }

    void discover() {
        errors.erase("filesystem_watch_failed");
        errors.erase("sessions_directory_read_failed");
#if defined(__linux__)
        for (auto it = watch_by_dir.begin(); it != watch_by_dir.end();) {
            if (directory(it->first)) { ++it; continue; }
            if (inotify_fd >= 0) ::inotify_rm_watch(inotify_fd, it->second);
            dir_by_watch.erase(it->second);
            it = watch_by_dir.erase(it);
        }
#elif defined(__APPLE__)
        for (auto it = watch_by_dir.begin(); it != watch_by_dir.end();) {
            if (directory(it->first) || regular(it->first)) { ++it; continue; }
            if (it->second >= 0) ::close(it->second);
            dir_by_watch.erase(it->second);
            it = watch_by_dir.erase(it);
        }
#endif
        const auto anchor = !pinned.empty() ? pinned.parent_path() : home;
        watch(anchor);
        watch(anchor.parent_path());
        if (!pinned.empty()) {
            dirty.insert(pinned);
#ifdef __APPLE__
            watch(pinned);
#endif
        } else {
            watch(home / "sqlite");
            watch(home / "log");
            watch(tui_log_dir);
#ifdef __APPLE__
            watch(config_file);
            if (directory(tui_log_dir)) {
                std::error_code log_ec;
                for (fs::directory_iterator it(tui_log_dir, log_ec), end; !log_ec && it != end; it.increment(log_ec)) {
                    if (regular(it->path()) && it->path().extension() == ".log") watch(it->path());
                }
            }
#endif
            if (background) {
                std::vector<std::pair<fs::file_time_type, fs::path>> candidates;
                scan(root, &candidates);
                std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
                    if (a.first != b.first) return a.first > b.first;
                    return a.second > b.second;
                });
                constexpr std::size_t kMaxStartupRollouts = 12;
                const std::size_t limit = std::min(candidates.size(), kMaxStartupRollouts);
                for (std::size_t i = 0; i < limit; ++i) {
                    dirty.insert(candidates[i].second);
                }
            } else {
                scan(root);
                for (const auto& [path, cursor] : cursors) {
                    dirty.insert(path);
                }
            }
#ifdef __APPLE__
            for (const auto& [path, cursor] : cursors) {
                watch(path);
            }
#endif
        }

        fs::path state, history, global_state_path, catalog_path;
        int state_version = -1, history_version = -1;
        if (pinned.empty()) {
            std::error_code ec;
            for (fs::directory_iterator it(home, ec), end; !ec && it != end; it.increment(ec)) {
                if (!regular(it->path())) continue;
                const auto [version, family] = database_name(path_text(it->path().filename()));
                if (family == "state" && version > state_version) {
                    state_version = version;
                    state = it->path();
                } else if (family == "thread_history" && version > history_version) {
                    history_version = version;
                    history = it->path();
                }
            }
            const auto gs_candidate = home / ".codex-global-state.sqlite";
            if (regular(gs_candidate)) global_state_path = gs_candidate;
            const auto cat_candidate = home / "sqlite" / "codex.db";
            if (regular(cat_candidate)) catalog_path = cat_candidate;
        }
        if (state != state_db) {
            state_db = std::move(state);
            state_stamp = {};
            state_loaded = false;
            stored.clear();
        }
        if (history != history_db) {
            history_db = std::move(history);
            history_stamp = {};
            history_loaded = false;
            turns.clear();
        }
        if (global_state_path != global_state_db) {
            global_state_db = std::move(global_state_path);
            global_state_stamp = {};
            global_state_loaded = false;
            global_state = {};
        }
        if (catalog_path != catalog_db) {
            catalog_db = std::move(catalog_path);
            catalog_stamp = {};
            catalog_loaded = false;
            catalog_chats.clear();
            active_chat_turns.clear();
            chat_turn_trackers.clear();
            catalog_initialized = false;
        }
#ifdef __APPLE__
        for (const auto* db_path : {&state_db, &history_db, &global_state_db, &catalog_db}) {
            if (!db_path->empty()) {
                watch(*db_path);
                watch(fs::path(path_text(*db_path) + "-wal"));
            }
        }
#elif defined(_WIN32)
        start_win_watch();
#endif
    }

    bool read_threads() {
        auto db = open_db(state_db);
        if (!db) return false;
        auto schema = prepare(db.get(), "PRAGMA table_info(threads)");
        if (!schema) return false;
        std::set<std::string> fields;
        int schema_status;
        while ((schema_status = sqlite3_step(schema.get())) == SQLITE_ROW) {
            fields.insert(column(schema.get(), 1));
        }
        if (schema_status != SQLITE_DONE) return false;
        const auto optional = [&](const char* name, const char* fallback = "NULL") {
            return fields.contains(name) ? name : fallback;
        };
        auto statement = prepare(db.get(), std::string("SELECT id, rollout_path, ") +
            optional("model") + ", " + optional("reasoning_effort") + ", " + optional("cwd") + ", " +
            optional("originator") + ", " + optional("source") + ", " + optional("thread_source") +
            ", " + optional("updated_at_ms", "0") + ", " + optional("archived", "0") + " FROM threads");
        if (!statement) return false;
        std::map<std::string, StoredThread> result;
        int status;
        while ((status = sqlite3_step(statement.get())) == SQLITE_ROW) {
            auto* row = statement.get();
            StoredThread entry;
            auto& info = entry.info;
            info.id = column(row, 0);
            if (info.id.empty()) continue;
            const auto path = column(row, 1);
            if (!path.empty()) info.path = absolute_path(utf8_path(path));
            if (!pinned.empty() && info.path != pinned) continue;
            info.model = column(row, 2);
            info.effort = column(row, 3);
            info.cwd = column(row, 4);
            const auto originator = column(row, 5);
            auto source = json::parse(column(row, 6), nullptr, false);
            if (source.is_discarded()) source = column(row, 6);
            info.source = codex_source(originator, source);
            info.child = codex_child(source) || column(row, 7) == "subagent";
            info.helper = codex_helper(originator);
            info.archived = sqlite3_column_int(row, 9);
            entry.metadata_time = sqlite3_column_int64(row, 8) / 1000.0;
            if (info.helper) continue;
            result.emplace(info.id, std::move(entry));
        }
        if (status != SQLITE_DONE) return false;
        stored = std::move(result);
        std::vector<std::pair<double, fs::path>> stored_rollouts;
        for (const auto& [id, entry] : stored) {
            const auto& info = entry.info;
            if (!info.archived && !info.path.empty() && is_rollout(info.path) &&
                !cursors.contains(info.path) && regular(info.path)) {
                watch(info.path.parent_path());
                if (!background || !pinned.empty()) {
                    dirty.insert(info.path);
                } else {
                    const auto turn_it = turns.find(id);
                    const bool active_turn = (turn_it != turns.end() && task_is_active(turn_it->second.state));
                    const bool is_route = (!global_state.route.thread_id.empty() && global_state.route.thread_id == id);
                    if (active_turn || is_route) {
                        dirty.insert(info.path);
                    } else {
                        stored_rollouts.emplace_back(entry.metadata_time, info.path);
                    }
                }
            }
        }
        if (!stored_rollouts.empty()) {
            std::sort(stored_rollouts.begin(), stored_rollouts.end(),
                      [](const auto& a, const auto& b) { return a.first > b.first; });
            constexpr std::size_t kMaxStoredRollouts = 8;
            const std::size_t limit = std::min(stored_rollouts.size(), kMaxStoredRollouts);
            for (std::size_t i = 0; i < limit; ++i) {
                dirty.insert(stored_rollouts[i].second);
            }
        }
        return true;
    }

    bool read_turns() {
        auto db = open_db(history_db);
        if (!db) return false;
        auto latest = prepare(db.get(), "SELECT turn_id, status, started_at, completed_at FROM thread_turns"
                                         " WHERE thread_id=?1 ORDER BY rollout_ordinal DESC LIMIT 1");
        if (!latest) return false;
        std::map<std::string, StoredTurn> result;
        std::set<std::string> ids;
        for (const auto& [id, entry] : stored) if (!entry.info.archived) ids.insert(id);
        for (const auto& [path, cursor] : cursors) if (!cursor.info.id.empty()) ids.insert(cursor.info.id);
        for (const auto& id : ids) {
            sqlite3_bind_text(latest.get(), 1, id.c_str(), -1, SQLITE_TRANSIENT);
            const auto status = sqlite3_step(latest.get());
            if (status == SQLITE_ROW) {
                result[id] = {column(latest.get(), 0), stored_state(column(latest.get(), 1)),
                              sqlite3_column_double(latest.get(), 2), sqlite3_column_double(latest.get(), 3)};
            } else if (status != SQLITE_DONE) return false;
            sqlite3_reset(latest.get());
        }
        turns = std::move(result);
        return true;
    }

    bool read_global_state() {
        auto db = open_db(global_state_db);
        if (!db) return false;
        auto statement = prepare(db.get(),
            "SELECT key, value FROM settings WHERE key IN ("
            "'desktop-last-route-v1', 'home-composer-mode-v1', "
            "'composer-recent-model-configurations-v1', 'desktop-local-model-default-upgrade', "
            "'chatgpt-last-selected-model-v1', 'chatgpt-last-selected-home-model-v1', "
            "'chatgpt-work-model-settings-v1', 'chatgpt-sidebar-state-v2')");
        if (!statement) return false;
        DesktopGlobalState next;
        std::string home_chat_model, home_chat_effort;
        std::string default_local_model;
        int status;
        while ((status = sqlite3_step(statement.get())) == SQLITE_ROW) {
            const auto key = column(statement.get(), 0);
            const auto raw = column(statement.get(), 1);
            if (raw.empty()) continue;
            auto parsed = json::parse(raw, nullptr, false);
            if (parsed.is_discarded() || parsed.is_null()) continue;
            if (key == "desktop-last-route-v1") {
                const auto route = parse_desktop_route(parsed);
                if (route.kind != DesktopRoute::Kind::NONE) next.route = route;
            } else if (key == "home-composer-mode-v1" && parsed.is_string()) {
                next.home_mode = lower_ascii_copy(parsed.get<std::string>());
            } else if (key == "composer-recent-model-configurations-v1" && parsed.is_array() && !parsed.empty()) {
                const auto& first = parsed.front();
                if (first.is_object()) {
                    const auto model = json_string(first, "model");
                    if (!model.empty()) {
                        next.local_model = model;
                        next.local_effort = json_string(first, "reasoningEffort");
                    }
                }
            } else if (key == "desktop-local-model-default-upgrade" && parsed.is_array() && !parsed.empty()) {
                if (parsed.front().is_string()) default_local_model = parsed.front().get<std::string>();
            } else if (key == "chatgpt-last-selected-model-v1" && parsed.is_object()) {
                const auto slug = json_string(parsed, "slug");
                if (!slug.empty()) {
                    next.chat_model = slug;
                    next.chat_effort = json_string(parsed, "thinkingEffort");
                }
            } else if (key == "chatgpt-last-selected-home-model-v1" && parsed.is_object()) {
                const auto slug = json_string(parsed, "slug");
                if (!slug.empty()) {
                    home_chat_model = slug;
                    home_chat_effort = json_string(parsed, "thinkingEffort");
                }
            } else if (key == "chatgpt-work-model-settings-v1" && parsed.is_object()) {
                std::string slug;
                if (const auto ms = parsed.find("modelSettings"); ms != parsed.end() && ms->is_object()) {
                    slug = json_string(*ms, "lastUsedModelSlug");
                    if (slug.empty()) slug = json_string(*ms, "defaultModelSlug");
                }
                if (slug.empty()) slug = json_string(parsed, "slug");
                if (slug.empty()) slug = normalize_work_version_id(json_string(parsed, "versionId"));
                if (!slug.empty()) next.work_model = std::move(slug);
                next.work_effort = json_string(parsed, "thinkingEffort");
                if (next.work_effort.empty()) next.work_effort = json_string(parsed, "syncedEffort");
            } else if (key == "chatgpt-sidebar-state-v2" && parsed.is_object()) {
                for (const auto& [acc_id, acc] : parsed.items()) {
                    if (!acc.is_object()) continue;
                    const auto pinned_it = acc.find("pinnedConversations");
                    if (pinned_it == acc.end() || !pinned_it->is_array()) continue;
                    for (const auto& item : *pinned_it) {
                        if (!item.is_object()) continue;
                        const auto conv_it = item.find("conversation");
                        if (conv_it == item.end() || !conv_it->is_object()) continue;
                        const auto id = json_string(*conv_it, "id");
                        const auto task_it = conv_it->find("isTask");
                        if (!id.empty() && task_it != conv_it->end() && task_it->is_boolean()) {
                            next.sidebar_is_task[id] = task_it->get<bool>();
                        }
                    }
                }
            }
        }
        if (status != SQLITE_DONE) return false;
        if (next.chat_model.empty() && !home_chat_model.empty()) {
            next.chat_model = std::move(home_chat_model);
            next.chat_effort = std::move(home_chat_effort);
        }
        if (next.local_model.empty() && !default_local_model.empty()) {
            next.local_model = std::move(default_local_model);
        }
        global_state = std::move(next);
        return true;
    }

    bool read_codex_catalog() {
        auto db = open_db(catalog_db);
        if (!db) return false;

        std::map<std::string, double> next_active;
        const double now = epoch_now();
        if (auto stmt = prepare(db.get(),
                "SELECT thread_id, MAX(observed_at_ms) FROM active_chat_turns GROUP BY thread_id")) {
            int status;
            while ((status = sqlite3_step(stmt.get())) == SQLITE_ROW) {
                const auto id = column(stmt.get(), 0);
                if (id.empty()) continue;
                const double observed_sec = sqlite3_column_double(stmt.get(), 1) / 1000.0;
                if (observed_sec > 0 && (now - observed_sec) > 86400.0) continue;
                next_active[id] = observed_sec > 0 ? observed_sec : now;
            }
            if (status != SQLITE_DONE) return false;
        }

        std::map<std::string, CatalogChatThread> next_chats;
        if (auto schema = prepare(db.get(), "PRAGMA table_info(local_thread_catalog)")) {
            std::set<std::string> fields;
            int schema_status;
            while ((schema_status = sqlite3_step(schema.get())) == SQLITE_ROW) {
                fields.insert(column(schema.get(), 1));
            }
            if (schema_status != SQLITE_DONE) return false;
            if (fields.contains("thread_id") && fields.contains("source_kind")) {
                const auto optional = [&](const char* name, const char* fallback = "NULL") {
                    return fields.contains(name) ? name : fallback;
                };
                std::string sql = std::string("SELECT thread_id, ") +
                    optional("conversation_origin") + ", " +
                    optional("chatgpt_async_status", "0") + ", " +
                    optional("source_created_at", "0") + ", " +
                    optional("source_updated_at", "0") + ", " +
                    optional("source_recency_at", "0") +
                    " FROM local_thread_catalog WHERE source_kind = 'chatgpt'";
                if (fields.contains("missing_candidate")) sql += " AND missing_candidate = 0";
                if (auto stmt = prepare(db.get(), sql)) {
                    int status;
                    while ((status = sqlite3_step(stmt.get())) == SQLITE_ROW) {
                        CatalogChatThread entry;
                        entry.id = column(stmt.get(), 0);
                        if (entry.id.empty()) continue;
                        entry.conversation_origin = lower_ascii_copy(column(stmt.get(), 1));
                        entry.async_status = sqlite3_column_int(stmt.get(), 2);
                        entry.created_at = sqlite3_column_double(stmt.get(), 3);
                        entry.updated_at = sqlite3_column_double(stmt.get(), 4);
                        entry.recency_at = sqlite3_column_double(stmt.get(), 5);
                        next_chats.emplace(entry.id, std::move(entry));
                    }
                    if (status != SQLITE_DONE) return false;
                }
            }
        }

        std::set<std::string> active_now;
        for (const auto& [id, observed_at] : next_active) {
            active_now.insert(id);
            auto& tracker = chat_turn_trackers[id];
            if (!tracker.active) {
                tracker.active = true;
                tracker.started_at = observed_at;
            }
        }
        for (const auto& [id, entry] : next_chats) {
            if (!is_async_status_active(entry.async_status)) continue;
            active_now.insert(id);
            auto& tracker = chat_turn_trackers[id];
            if (!tracker.active) {
                tracker.active = true;
                const double ts = std::max(entry.updated_at, entry.recency_at);
                tracker.started_at = ts > 0 ? ts : now;
            }
        }
        for (auto& [id, tracker] : chat_turn_trackers) {
            if (tracker.active && !active_now.contains(id)) {
                tracker.active = false;
                tracker.completed_at = now;
                if (catalog_initialized) ++tracker.completion_serial;
            }
        }
        catalog_initialized = true;
        active_chat_turns = std::move(next_active);
        catalog_chats = std::move(next_chats);
        return true;
    }

    bool refresh_databases(bool reconcile) {
        const auto stamps = [](const fs::path& path) {
            auto wal = path;
            wal += "-wal";
            return std::pair{stamp(path), stamp(wal)};
        };
        const bool force_reopen = !background && reconcile;
        bool any_changed = false;
        bool metadata_changed = false;
        if (!state_db.empty()) {
            const auto current = stamps(state_db);
            if (!state_loaded || force_reopen || current != state_stamp ||
                errors.contains("state_database_read_failed")) {
                any_changed = true;
                metadata_changed = read_threads();
                if (metadata_changed) {
                    state_stamp = current;
                    state_loaded = true;
                    errors.erase("state_database_read_failed");
                } else errors.insert("state_database_read_failed");
            }
        }
        if (!history_db.empty()) {
            const auto current = stamps(history_db);
            if (!history_loaded || force_reopen || metadata_changed || current != history_stamp ||
                errors.contains("history_database_read_failed")) {
                any_changed = true;
                if (read_turns()) {
                    history_stamp = current;
                    history_loaded = true;
                    errors.erase("history_database_read_failed");
                } else errors.insert("history_database_read_failed");
            }
        }
        if (!global_state_db.empty()) {
            const auto current = stamps(global_state_db);
            if (!global_state_loaded || force_reopen || current != global_state_stamp ||
                errors.contains("global_state_database_read_failed")) {
                any_changed = true;
                if (read_global_state()) {
                    global_state_stamp = current;
                    global_state_loaded = true;
                    errors.erase("global_state_database_read_failed");
                } else errors.insert("global_state_database_read_failed");
            }
        }
        if (!catalog_db.empty()) {
            const auto current = stamps(catalog_db);
            if (!catalog_loaded || force_reopen || current != catalog_stamp ||
                errors.contains("catalog_database_read_failed")) {
                any_changed = true;
                if (read_codex_catalog()) {
                    catalog_stamp = current;
                    catalog_loaded = true;
                    errors.erase("catalog_database_read_failed");
                } else errors.insert("catalog_database_read_failed");
            }
        }
        return any_changed;
    }

    void process_line(Cursor& cursor) {
        auto value = json::parse(cursor.partial, nullptr, false);
        if (!value.is_object()) {
            ++cursor.info.malformed_records;
            return;
        }
        auto parsed = parse_codex_record(value);
        if (parsed.metadata) {
            auto& meta = *parsed.metadata;
            if (!meta.id.empty()) cursor.info.id = std::move(meta.id);
            if (!meta.cwd.empty()) cursor.info.cwd = std::move(meta.cwd);
            if (meta.source != SessionSource::UNKNOWN) cursor.info.source = meta.source;
            cursor.info.child = cursor.info.child || meta.child;
            cursor.info.helper = cursor.info.helper || meta.helper;
        }
        if (cursor.info.helper) return;
        if (parsed.event) cursor.engine.apply(cursor.info, *parsed.event, cursor.replay);
        if (!parsed.limits.empty() && parsed.limits_timestamp >= limits_time) {
            limits_time = parsed.limits_timestamp;
            rate_limits = std::move(parsed.limits);
            rate_limits["updated_at"] = limits_time;
        }
    }

    // Returns bytes read so bursts cannot monopolize the worker loop.
    std::uintmax_t tail(const fs::path& path, bool reset, std::uintmax_t budget) {
        const auto current = stamp(path);
        if (!current.exists) {
            cursors.erase(path);
            return 0;
        }
        auto& cursor = cursors[path];
        if (!reset && current == cursor.observed && cursor.offset == current.size) return 0;
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            errors.insert("rollout_read_failed");
            dirty.insert(path);
            return 0;
        }
        const auto identity = file_id(path);
        if (reset || current.size < cursor.offset ||
            (!cursor.identity.empty() && !identity.empty() && cursor.identity != identity) ||
            (cursor.offset > 0 && boundary_hash(input, cursor.offset) != cursor.boundary_hash)) {
            cursor = Cursor{};
        }
        cursor.identity = identity;
        cursor.info.path = path;
        cursor.info.has_rollout = true;
        cursor.observed = current;
        constexpr std::uintmax_t kLargeRolloutThreshold = 2ULL * 1024 * 1024;
        constexpr std::uintmax_t kHeadSampleBytes = 64ULL * 1024;
        constexpr std::uintmax_t kTailSampleBytes = 1024ULL * 1024;
        std::uintmax_t total = 0;
        if (background && cursor.offset == 0 && current.size > kLargeRolloutThreshold) {
            // Avoid reading tens/hundreds of megabytes of historical transcript on initial open:
            // parse the first <=64 KiB for session_meta, then jump straight to the last 1 MiB.
            input.clear();
            input.seekg(0);
            std::string head_line;
            std::uintmax_t head_bytes = 0;
            while (head_bytes < kHeadSampleBytes && std::getline(input, head_line)) {
                head_bytes += head_line.size() + 1;
                if (!head_line.empty() && head_line.size() <= 4 * 1024 * 1024) {
                    cursor.partial = std::move(head_line);
                    process_line(cursor);
                    cursor.partial.clear();
                }
                if (!cursor.info.id.empty() && cursor.info.source != SessionSource::UNKNOWN) break;
            }
            total += head_bytes;
            const std::uintmax_t tail_start = current.size - kTailSampleBytes;
            input.clear();
            if (input.seekg(static_cast<std::streamoff>(tail_start))) {
                std::string discard;
                std::getline(input, discard);
                const auto pos = input.tellg();
                if (pos >= 0 && static_cast<std::uintmax_t>(pos) <= current.size) {
                    cursor.offset = static_cast<std::uintmax_t>(pos);
                    cursor.partial.clear();
                    cursor.dropping = false;
                }
            }
        }
        input.clear();
        if (!input.seekg(static_cast<std::streamoff>(cursor.offset))) {
            errors.insert("rollout_read_failed");
            dirty.insert(path);
            return total;
        }
        char buffer[32768];
        const auto remaining_bytes = current.size > cursor.offset ? (current.size - cursor.offset) : 0;
        const auto available = std::min(budget, remaining_bytes);
        constexpr std::size_t max_line = 4 * 1024 * 1024;
        std::uintmax_t read_now = 0;
        while (read_now < available && input) {
            const auto length = static_cast<std::streamsize>(std::min<std::uintmax_t>(sizeof(buffer), available - read_now));
            input.read(buffer, length);
            const auto count = static_cast<std::size_t>(input.gcount());
            read_now += count;
            total += count;
            cursor.offset += count;
            std::string_view remaining(buffer, count);
            while (!remaining.empty()) {
                const auto newline = remaining.find('\n');
                const auto part = remaining.substr(0, newline);
                if (!cursor.dropping && cursor.partial.size() + part.size() <= max_line) {
                    cursor.partial.append(part);
                } else if (!cursor.dropping) {
                    cursor.dropping = true;
                    ++cursor.info.malformed_records;
                    std::string{}.swap(cursor.partial);
                }
                if (newline == std::string_view::npos) break;
                if (!cursor.dropping && !cursor.partial.empty()) process_line(cursor);
                cursor.dropping = false;
                cursor.partial.clear();
                remaining.remove_prefix(newline + 1);
            }
        }
        if (cursor.partial.empty() && cursor.partial.capacity() > sizeof(buffer)) std::string{}.swap(cursor.partial);
        if (total) cursor.boundary_hash = boundary_hash(input, cursor.offset);
        if (cursor.offset == current.size) cursor.replay = false;
        else dirty.insert(path);
        return total;
    }

    bool apply_observations() {
        std::vector<std::pair<std::string, SessionEvent>> events;
        {
            const std::lock_guard lock(incoming_mutex);
            events.swap(incoming);
        }
        bool changed = false;
        for (auto& [id, event] : events) {
            for (auto& [path, cursor] : cursors) {
                if (cursor.info.id != id || cursor.replay) continue;
                changed |= cursor.engine.apply(cursor.info, event);
            }
        }
        return changed;
    }

    void prime_rate_limits(const std::vector<std::pair<fs::file_time_type, fs::path>>& ordered) {
        constexpr std::uintmax_t kTailWindow = 512 * 1024;
        std::size_t inspected = 0;
        for (const auto& [mtime, path] : ordered) {
            (void)mtime;
            if (inspected >= 4) break;
            const auto st = stamp(path);
            if (!st.exists || st.size == 0) continue;
            ++inspected;
            std::ifstream in(path, std::ios::binary);
            if (!in) continue;
            const std::uintmax_t start = st.size > kTailWindow ? (st.size - kTailWindow) : 0;
            in.seekg(static_cast<std::streamoff>(start));
            std::string line;
            if (start > 0) std::getline(in, line); // discard partial first line
            while (std::getline(in, line)) {
                if (line.find("rate_limits") == std::string::npos) continue;
                auto value = json::parse(line, nullptr, false);
                if (!value.is_object()) continue;
                auto parsed = parse_codex_record(value);
                if (!parsed.limits.empty() && parsed.limits_timestamp >= limits_time) {
                    limits_time = parsed.limits_timestamp;
                    rate_limits = std::move(parsed.limits);
                    rate_limits["updated_at"] = limits_time;
                }
            }
            if (!rate_limits.empty()) break;
        }
    }

    bool refresh_cli_selection(bool scan_dir = true) {
        if (!pinned.empty()) return false;
        bool changed = false;

        const auto cur_cfg = stamp(config_file);
        if (!config_initialized || cur_cfg != config_stamp) {
            CliModelSelection next = cur_cfg.exists ? parse_codex_config_file(config_file) : CliModelSelection{};
            if (config_initialized && (next.model != cli_config_selection.model ||
                                       next.effort != cli_config_selection.effort)) {
                next.live_change = !next.model.empty();
                if (next.live_change) next.timestamp = std::max(next.timestamp, epoch_now());
            } else if (!config_initialized) {
                next.live_change = false;
            } else {
                next.live_change = cli_config_selection.live_change;
                next.timestamp = cli_config_selection.timestamp;
            }
            if (next != cli_config_selection) changed = true;
            cli_config_selection = std::move(next);
            config_stamp = cur_cfg;
            config_initialized = true;
        }

        const auto now = Clock::now();
        if (scan_dir || !background || known_tui_logs.empty() || now >= next_tui_dir_scan) {
            next_tui_dir_scan = now + 2s;
            std::vector<std::pair<fs::file_time_type, fs::path>> logs;
            if (directory(tui_log_dir)) {
                std::error_code ec;
                for (fs::directory_iterator it(tui_log_dir, ec), end; !ec && it != end; it.increment(ec)) {
                    std::error_code entry_ec;
                    if (!it->is_regular_file(entry_ec) || entry_ec) continue;
                    const auto p = it->path();
                    if (p.extension() != ".log") continue;
                    const auto mt = it->last_write_time(entry_ec);
                    logs.emplace_back(entry_ec ? fs::file_time_type::min() : mt, p);
                }
            }
            std::sort(logs.begin(), logs.end(), [](const auto& a, const auto& b) {
                if (a.first != b.first) return a.first > b.first;
                return a.second > b.second;
            });
            constexpr std::size_t kMaxTuiLogs = 8;
            if (logs.size() > kMaxTuiLogs) logs.resize(kMaxTuiLogs);
            known_tui_logs.clear();
            known_tui_logs.reserve(logs.size());
            for (auto& [mt, p] : logs) {
                (void)mt;
                known_tui_logs.push_back(std::move(p));
            }
        }

        std::set<fs::path> active_logs;
        CliModelSelection best_tui;
        for (const auto& path : known_tui_logs) {
            active_logs.insert(path);
            const auto st = stamp(path);
            if (!st.exists) continue;
            auto it = tui_log_cache.find(path);
            if (it == tui_log_cache.end() || it->second.first != st) {
                auto parsed = parse_tui_log_selection(path, st);
                it = tui_log_cache.insert_or_assign(path, std::pair{st, std::move(parsed)}).first;
            }
            const auto& candidate = it->second.second;
            if (!candidate.model.empty() && candidate.timestamp >= best_tui.timestamp) {
                best_tui = candidate;
            }
        }
        for (auto it = tui_log_cache.begin(); it != tui_log_cache.end();) {
            if (!active_logs.contains(it->first)) it = tui_log_cache.erase(it);
            else ++it;
        }
        if (best_tui != tui_log_selection) {
            tui_log_selection = std::move(best_tui);
            changed = true;
        }
        return changed;
    }

    CliModelSelection effective_cli_selection() const {
        if (tui_log_selection.model.empty()) return cli_config_selection;
        if (cli_config_selection.model.empty()) return tui_log_selection;
        if (cli_config_selection.live_change &&
            cli_config_selection.timestamp > tui_log_selection.timestamp + 0.5) {
            return cli_config_selection;
        }
        if (cli_config_selection.timestamp > tui_log_selection.timestamp + 2.0) {
            return cli_config_selection;
        }
        return tui_log_selection;
    }

    void refresh() {
        const auto now = Clock::now();
        const bool is_active = !background || active_hint.load(std::memory_order_relaxed);
        const bool reconcile = now >= next_reconcile;
        if (reconcile) {
            next_reconcile = now + (is_active ? 60s : 180s);
            discover();
        }
        for (const auto& path : std::exchange(new_dirs, {})) scan(path);
        if (!background) {
            for (const auto& [path, cursor] : cursors) dirty.insert(path);
        }
#ifdef _WIN32
        else if (is_active) {
            // Belt-and-suspenders: NTFS may delay ReadDirectoryChangesW on unclosed rollout handles.
            // Only probe active or recently-updated rollout handles (not hundreds of closed historical files).
            std::vector<std::pair<double, const fs::path*>> probe_list;
            probe_list.reserve(cursors.size());
            for (const auto& [path, cursor] : cursors) {
                if (dirty.contains(path)) continue;
                const double score = task_is_active(cursor.info.state)
                    ? (cursor.info.last_event_time + 1e9)
                    : cursor.info.last_event_time;
                probe_list.emplace_back(score, &path);
            }
            constexpr std::size_t kMaxWinProbes = 6;
            if (probe_list.size() > kMaxWinProbes) {
                std::partial_sort(probe_list.begin(), probe_list.begin() + kMaxWinProbes, probe_list.end(),
                                  [](const auto& a, const auto& b) { return a.first > b.first; });
                probe_list.resize(kMaxWinProbes);
            }
            for (const auto& [score, path_ptr] : probe_list) {
                (void)score;
                const auto& path = *path_ptr;
                const auto& cursor = cursors.at(path);
                const auto cur = stamp(path);
                if (!cur.exists || cur != cursor.observed || cur.size != cursor.offset) {
                    dirty.insert(path);
                }
            }
        }
#endif

        auto changed = std::exchange(dirty, {});
        std::vector<std::pair<fs::file_time_type, fs::path>> ordered;
        ordered.reserve(changed.size());
        for (const auto& path : changed) {
            std::error_code ec;
            const auto mt = fs::last_write_time(path, ec);
            ordered.emplace_back(ec ? fs::file_time_type::min() : mt, path);
        }
        std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
            if (a.first != b.first) return a.first > b.first;
            return a.second > b.second;
        });
        if (!limits_primed && !ordered.empty()) {
            prime_rate_limits(ordered);
            limits_primed = true;
        }

        auto budget = background ? 16ULL * 1024 * 1024 : UINT64_MAX;
        if (!ordered.empty()) errors.erase("rollout_read_failed");
        bool files_changed = !ordered.empty();
        for (const auto& [mt, path] : ordered) {
            (void)mt;
            if (!budget) {
                dirty.insert(path);
                continue;
            }
            const auto consumed = tail(path, forced_resets.erase(path) != 0,
                                       background ? std::min<std::uintmax_t>(budget, 4 * 1024 * 1024) : budget);
            budget = (consumed >= budget) ? 0 : (budget - consumed);
        }
        if (cli_selection_dirty || now >= next_database || reconcile || !background) {
#ifdef _WIN32
            next_database = now + (is_active ? 500ms : 5s);
#else
            next_database = now + (is_active ? 2s : 10s);
#endif
            const bool had_cli_dirty = cli_selection_dirty;
            cli_selection_dirty = false;
            if (refresh_cli_selection(had_cli_dirty || reconcile)) files_changed = true;
            if (refresh_databases(reconcile)) files_changed = true;
        }
        const bool observed = apply_observations();
        if (files_changed || reconcile || observed) publish();
    }

    void publish() {
        auto result = std::make_shared<SessionInventory>();
        result->ready = true;
        const auto add_source = [&](const char* type, const fs::path& path, bool available) {
            if (!path.empty()) result->sources.push_back({{"type", type}, {"path", path_text(path)}, {"available", available}});
        };
        add_source("rollouts", root, directory(root));
        add_source("pinned_rollout", pinned, regular(pinned));
        add_source("state_database", state_db, !state_db.empty());
        add_source("turn_history_database", history_db, !history_db.empty());
        add_source("global_state_database", global_state_db, !global_state_db.empty());
        add_source("codex_catalog_database", catalog_db, !catalog_db.empty());
        if (pinned.empty()) {
            add_source("codex_config", config_file, regular(config_file));
            add_source("codex_tui_logs", tui_log_dir, directory(tui_log_dir));
        }
        result->errors = errors;
        result->rate_limits = rate_limits;

        std::map<fs::path, std::string_view> ids_by_path;
        for (const auto& [id, entry] : stored)
            if (!entry.info.path.empty()) ids_by_path.try_emplace(entry.info.path, id);
        std::map<std::string, SessionInfo> by_id;
        for (const auto& [path, cursor] : cursors) {
            auto info = cursor.info;
            if (info.helper || cursor.replay) continue;
            if (info.id.empty()) {
                if (const auto stored_id = ids_by_path.find(path); stored_id != ids_by_path.end()) {
                    info.id = stored_id->second;
                } else {
                    if (info.malformed_records) result->errors.push_back("rollout_without_session_meta");
                    continue;
                }
            }
            auto it = by_id.find(info.id);
            if (it == by_id.end() || info.last_event_time > it->second.last_event_time)
                by_id[info.id] = std::move(info);
        }
        for (const auto& [id, entry] : stored) {
            auto [it, inserted] = by_id.try_emplace(id, entry.info);
            auto& info = it->second;
            if (info.model.empty()) {
                info.model = entry.info.model;
                if (info.effort.empty()) info.effort = entry.info.effort;
            }
            if (info.cwd.empty()) info.cwd = entry.info.cwd;
            if (info.source == SessionSource::UNKNOWN) info.source = entry.info.source;
            info.child = info.child || entry.info.child;
            info.archived = entry.info.archived;
            if (inserted) {
                info.last_event_time = entry.metadata_time;
                info.reason = "state_database.metadata_only";
            }
        }
        for (auto& [id, info] : by_id) {
            if (auto turn = turns.find(id); turn != turns.end()) apply_stored_turn(info, turn->second);
            if (info.mode.empty() && info.source == SessionSource::CODEX_DESKTOP) info.mode = "code";
        }

        // Publish Codex App Chat and GPT Work sessions from local_thread_catalog,
        // active_chat_turns, and .codex-global-state.sqlite.
        if (pinned.empty() && (!catalog_chats.empty() || !active_chat_turns.empty() ||
                               global_state.route.kind != DesktopRoute::Kind::NONE ||
                               !global_state.home_mode.empty() ||
                               !global_state.local_model.empty())) {
            auto classify_chat_mode = [&](const std::string& id) -> std::string {
                if (global_state.route.kind == DesktopRoute::Kind::WORK &&
                    global_state.route.thread_id == id) {
                    return "work";
                }
                if (const auto it = catalog_chats.find(id); it != catalog_chats.end()) {
                    if (it->second.conversation_origin == "tpp") return "work";
                }
                if (const auto it = global_state.sidebar_is_task.find(id);
                    it != global_state.sidebar_is_task.end() && it->second) {
                    return "work";
                }
                if (global_state.route.kind == DesktopRoute::Kind::HOME &&
                    global_state.home_mode == "work") {
                    return "work";
                }
                return "chat";
            };

            std::set<std::string> chat_ids;
            for (const auto& [id, ts] : active_chat_turns) chat_ids.insert(id);
            for (const auto& [id, tracker] : chat_turn_trackers) {
                if (tracker.active || tracker.completion_serial > 0) chat_ids.insert(id);
            }
            if ((global_state.route.kind == DesktopRoute::Kind::CHAT_OR_WORK ||
                 global_state.route.kind == DesktopRoute::Kind::WORK) &&
                !global_state.route.thread_id.empty()) {
                chat_ids.insert(global_state.route.thread_id);
            }

            std::string newest_chat_id, newest_work_id;
            double newest_chat_ts = -1.0, newest_work_ts = -1.0;
            for (const auto& [id, entry] : catalog_chats) {
                if (is_async_status_active(entry.async_status) || entry.async_status == 4) {
                    chat_ids.insert(id);
                }
                const double ts = std::max(entry.updated_at, entry.recency_at);
                if (entry.conversation_origin == "tpp") {
                    if (ts > newest_work_ts) {
                        newest_work_ts = ts;
                        newest_work_id = id;
                    }
                } else {
                    if (ts > newest_chat_ts) {
                        newest_chat_ts = ts;
                        newest_chat_id = id;
                    }
                }
            }
            if (!newest_chat_id.empty()) chat_ids.insert(newest_chat_id);
            if (!newest_work_id.empty()) chat_ids.insert(newest_work_id);

            for (const auto& id : chat_ids) {
                if (by_id.contains(id)) continue;
                SessionInfo info;
                info.id = id;
                info.source = SessionSource::CODEX_DESKTOP;
                info.mode = classify_chat_mode(id);
                if (info.mode == "work") {
                    info.model = !global_state.work_model.empty() ? global_state.work_model : global_state.chat_model;
                    info.effort = !global_state.work_effort.empty() ? global_state.work_effort : global_state.chat_effort;
                } else {
                    info.model = !global_state.chat_model.empty() ? global_state.chat_model : global_state.work_model;
                    info.effort = !global_state.chat_effort.empty() ? global_state.chat_effort : global_state.work_effort;
                }

                double catalog_ts = 0.0;
                int async_status = 0;
                if (const auto it = catalog_chats.find(id); it != catalog_chats.end()) {
                    catalog_ts = std::max({it->second.created_at, it->second.updated_at, it->second.recency_at});
                    async_status = it->second.async_status;
                }

                const auto active_it = active_chat_turns.find(id);
                const bool in_active_turns = active_it != active_chat_turns.end();
                const bool async_active = is_async_status_active(async_status);
                const auto tracker_it = chat_turn_trackers.find(id);
                const ChatTurnTracker tracker = tracker_it != chat_turn_trackers.end() ? tracker_it->second : ChatTurnTracker{};

                if (in_active_turns || async_active) {
                    const bool thinking = (info.mode == "chat" && is_thinking_chat_model(info.model));
                    info.state = thinking ? TaskState::THINKING : TaskState::WORKING;
                    info.sprite = thinking ? PetState::THINKING : PetState::WORKING;
                    info.turn_started_at = tracker.started_at > 0
                        ? tracker.started_at
                        : (in_active_turns ? active_it->second : catalog_ts);
                    info.last_event_time = std::max(catalog_ts, info.turn_started_at);
                    info.last_event = in_active_turns ? "codex.active_chat_turns" : "codex.chatgpt_async_status";
                    info.reason = info.last_event;
                    info.completion_serial = tracker.completion_serial;
                } else if (tracker.completion_serial > 0 || async_status == 4) {
                    info.state = TaskState::COMPLETED;
                    info.sprite = PetState::IDLE;
                    info.completion_serial = tracker.completion_serial;
                    info.last_event_time = std::max(catalog_ts, tracker.completed_at);
                    info.last_event = tracker.completion_serial > 0
                        ? "codex.active_chat_turn_completed"
                        : "codex.chatgpt_async_unread";
                    info.reason = info.last_event;
                } else {
                    info.state = TaskState::IDLE;
                    info.sprite = PetState::IDLE;
                    info.last_event_time = catalog_ts;
                    info.last_event = info.mode == "work" ? "codex_app.work" : "codex_app.chat";
                    info.reason = info.last_event;
                }
                by_id.emplace(id, std::move(info));
            }

            if (global_state.route.kind == DesktopRoute::Kind::LOCAL && !global_state.route.thread_id.empty()) {
                result->active_desktop_session_id = global_state.route.thread_id;
                result->desktop_mode = "code";
            } else if ((global_state.route.kind == DesktopRoute::Kind::CHAT_OR_WORK ||
                        global_state.route.kind == DesktopRoute::Kind::WORK) &&
                       !global_state.route.thread_id.empty()) {
                result->active_desktop_session_id = global_state.route.thread_id;
                if (const auto it = by_id.find(global_state.route.thread_id); it != by_id.end()) {
                    result->desktop_mode = it->second.mode;
                } else {
                    result->desktop_mode = classify_chat_mode(global_state.route.thread_id);
                }
            } else if ((global_state.route.kind == DesktopRoute::Kind::HOME ||
                        global_state.route.kind == DesktopRoute::Kind::NONE) &&
                       (global_state.home_mode == "chat" || global_state.home_mode == "work")) {
                const std::string mode = global_state.home_mode;
                const std::string synthetic_id = "codex-app:" + mode;
                SessionInfo home_info;
                home_info.id = synthetic_id;
                home_info.source = SessionSource::CODEX_DESKTOP;
                home_info.mode = mode;
                if (mode == "work") {
                    home_info.model = !global_state.work_model.empty() ? global_state.work_model : global_state.chat_model;
                    home_info.effort = !global_state.work_effort.empty() ? global_state.work_effort : global_state.chat_effort;
                } else {
                    home_info.model = !global_state.chat_model.empty() ? global_state.chat_model : global_state.work_model;
                    home_info.effort = !global_state.chat_effort.empty() ? global_state.chat_effort : global_state.work_effort;
                }
                home_info.state = TaskState::IDLE;
                home_info.sprite = PetState::IDLE;
                home_info.last_event = "codex_app.home_" + mode;
                home_info.reason = home_info.last_event;
                by_id.emplace(synthetic_id, std::move(home_info));
                result->active_desktop_session_id = synthetic_id;
                result->desktop_mode = mode;
            } else if ((global_state.route.kind == DesktopRoute::Kind::HOME ||
                        global_state.route.kind == DesktopRoute::Kind::NONE) &&
                       !global_state.local_model.empty()) {
                const std::string synthetic_id = "codex-app:code";
                SessionInfo home_info;
                home_info.id = synthetic_id;
                home_info.source = SessionSource::CODEX_DESKTOP;
                home_info.mode = "code";
                home_info.model = global_state.local_model;
                home_info.effort = global_state.local_effort;
                home_info.state = TaskState::IDLE;
                home_info.sprite = PetState::IDLE;
                home_info.last_event = "codex_app.home_code";
                home_info.reason = home_info.last_event;
                by_id.emplace(synthetic_id, std::move(home_info));
                result->active_desktop_session_id = synthetic_id;
                result->desktop_mode = "code";
            }
        }

        if (pinned.empty()) {
            const auto cli_sel = effective_cli_selection();
            if (!cli_sel.model.empty()) {
                double newest_cli_ts = 0.0;
                for (const auto& [id, info] : by_id) {
                    (void)id;
                    if (info.helper || info.archived || info.child || info.source != SessionSource::CODEX_CLI) {
                        continue;
                    }
                    newest_cli_ts = std::max(newest_cli_ts, info.last_event_time);
                }
                const bool beats = cli_sel.from_tui_log ? (cli_sel.timestamp > newest_cli_ts)
                                 : cli_sel.live_change  ? (cli_sel.timestamp >= newest_cli_ts)
                                                        : (cli_sel.timestamp > newest_cli_ts + 2.0);
                if (beats) {
                    SessionInfo info;
                    info.id = "codex-cli:selection";
                    info.source = SessionSource::CODEX_CLI;
                    info.model = cli_sel.model;
                    info.effort = cli_sel.effort;
                    info.path = cli_sel.source_path;
                    info.state = TaskState::IDLE;
                    info.sprite = PetState::IDLE;
                    info.last_event_time = cli_sel.timestamp;
                    info.last_event = cli_sel.from_tui_log ? "codex_cli.tui_log" : "codex_cli.config";
                    info.reason = info.last_event;
                    result->active_cli_session_id = info.id;
                    by_id.emplace(info.id, std::move(info));
                }
            }
        }

        for (auto& [id, info] : by_id) {
            result->sessions.push_back(std::move(info));
        }
        {
            const std::lock_guard lock(inventory_mutex);
            inventory = std::move(result);
        }
    }
};

SessionManager::SessionManager(bool background, std::filesystem::path home_override)
    : impl_(std::make_unique<Impl>(background, std::move(home_override))) {}
SessionManager::~SessionManager() = default;

std::shared_ptr<const SessionInventory> SessionManager::poll() {
    if (!impl_->background) {
        impl_->drain_inotify();
#ifdef _WIN32
        impl_->drain_win_watch(false);
#endif
        impl_->refresh();
    }
    const std::lock_guard lock(impl_->inventory_mutex);
    return impl_->inventory;
}

void SessionManager::observe(std::vector<std::pair<std::string, SessionEvent>> events) {
    if (events.empty()) return;
    const std::lock_guard lock(impl_->incoming_mutex);
    impl_->incoming.insert(impl_->incoming.end(), std::make_move_iterator(events.begin()),
                           std::make_move_iterator(events.end()));
}

void SessionManager::set_active(bool active) {
    const bool prev = impl_->active_hint.exchange(active, std::memory_order_relaxed);
    if (active && !prev) {
        impl_->wake_worker();
    }
}

const fs::path& SessionManager::codex_home() const { return impl_->home; }

bool matches_codex_filter(const SessionInfo& session, CodexSessionFilter filter) {
    switch (filter) {
        case CodexSessionFilter::APP_ONLY:
            return session.source == SessionSource::CODEX_DESKTOP || session.source == SessionSource::CODEX_IDE;
        case CodexSessionFilter::CLI_ONLY: return session.source == SessionSource::CODEX_CLI;
        case CodexSessionFilter::ANY: return true;
    }
    return false;
}

const SessionInfo* select_codex_session(const SessionInventory& inventory, CodexSessionFilter filter,
                                       std::string_view workspace, std::string_view pinned,
                                       std::string_view previous) {
    constexpr double kActiveStaleSec = 300.0;
    const double now = epoch_now();
    const SessionInfo* best = nullptr;
    const bool use_desktop_route =
        filter == CodexSessionFilter::APP_ONLY && workspace.empty() && !inventory.active_desktop_session_id.empty();
    const auto rank = [&](const SessionInfo& session) {
        const bool active = task_is_active(session.state);
        const double ref_ts = std::max(session.last_event_time, session.turn_started_at);
        const bool fresh_active = active && (ref_ts <= 0.0 || (now - ref_ts) <= kActiveStaleSec);
        const bool matches_route = use_desktop_route && session.id == inventory.active_desktop_session_id;
        const bool matches_cli = filter == CodexSessionFilter::CLI_ONLY &&
            !inventory.active_cli_session_id.empty() && session.id == inventory.active_cli_session_id;
        return std::tuple{workspace_matches(session.cwd, workspace) || matches_cli, fresh_active,
                          matches_route || matches_cli,
                          fresh_active ? session.turn_started_at : session.last_event_time, session.id == previous};
    };
    for (const auto& session : inventory.sessions) {
        if (session.helper || session.archived || !matches_codex_filter(session, filter)) continue;
        if (!pinned.empty() && session.id == pinned) return &session;
        if (session.child) continue;
        if (!best || rank(session) > rank(*best)) best = &session;
    }
    return best;
}

} // namespace aigirl
