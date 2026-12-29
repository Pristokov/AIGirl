// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef ERROR
#undef ERROR
#endif
#else
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <sys/file.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/sysctl.h>
#include <sys/time.h>
#endif
#endif

namespace aigirl {

bool is_autostart_enabled();
bool set_autostart_enabled(bool enabled, std::string* status_out = nullptr);

namespace detail {

inline uint64_t fnv1a_64(std::string_view text) {
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : text) {
        hash ^= static_cast<uint64_t>(c);
        hash *= 1099511628211ULL;
    }
    return hash;
}

inline std::string hex_u64(uint64_t value) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<size_t>(i)] = kHex[value & 0xFU];
        value >>= 4;
    }
    return out;
}

#ifdef _WIN32
inline std::wstring wide_ascii(const std::string& s) {
    return std::wstring(s.begin(), s.end());
}
#endif

} // namespace detail

#ifdef _WIN32
inline std::wstring app_instance_mutex_name() {
    if (const char* override_sock = std::getenv("AIGIRL_SOCKET_PATH"); override_sock && *override_sock) {
        return L"Local\\AIGirl_SingleInstance_Mutex_" + detail::wide_ascii(detail::hex_u64(detail::fnv1a_64(override_sock)));
    }
    return L"Local\\AIGirl_SingleInstance_Mutex";
}

inline std::wstring monitor_instance_mutex_name() {
    if (const char* override_sock = std::getenv("AIGIRL_SOCKET_PATH"); override_sock && *override_sock) {
        return L"Local\\AIGirl_Monitor_SingleInstance_Mutex_" + detail::wide_ascii(detail::hex_u64(detail::fnv1a_64(override_sock)));
    }
    return L"Local\\AIGirl_Monitor_SingleInstance_Mutex";
}

inline std::wstring monitor_stop_event_name() {
    if (const char* override_sock = std::getenv("AIGIRL_SOCKET_PATH"); override_sock && *override_sock) {
        return L"Local\\AIGirl_Monitor_Stop_Event_" + detail::wide_ascii(detail::hex_u64(detail::fnv1a_64(override_sock)));
    }
    return L"Local\\AIGirl_Monitor_Stop_Event";
}

inline std::filesystem::path monitor_dismiss_marker_path() {
    std::filesystem::path base;
    if (const char* override_sock = std::getenv("AIGIRL_SOCKET_PATH"); override_sock && *override_sock) {
        wchar_t tmp_dir[MAX_PATH + 1]{};
        const DWORD n = GetTempPathW(MAX_PATH, tmp_dir);
        base = (n > 0 && n <= MAX_PATH) ? std::filesystem::path(tmp_dir) : std::filesystem::temp_directory_path();
        return base / ("ai_girl_" + detail::hex_u64(detail::fnv1a_64(override_sock)) + ".dismissed");
    }
    if (const wchar_t* appdata = _wgetenv(L"APPDATA"); appdata && *appdata) {
        return std::filesystem::path(appdata) / L"aigirl" / L"monitor_dismissed.flag";
    }
    wchar_t tmp_dir[MAX_PATH + 1]{};
    const DWORD n = GetTempPathW(MAX_PATH, tmp_dir);
    base = (n > 0 && n <= MAX_PATH) ? std::filesystem::path(tmp_dir) : std::filesystem::temp_directory_path();
    return base / "ai_girl_monitor_dismissed.flag";
}

inline std::string current_session_boot_token() {
    DWORD session_id = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session_id);
    const auto now_sec = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const auto uptime_sec = static_cast<long long>(GetTickCount64() / 1000ULL);
    const long long boot_epoch = static_cast<long long>(now_sec) - uptime_sec;
    return "win:" + std::to_string(session_id) + ":" + std::to_string(boot_epoch);
}

inline bool boot_tokens_match(std::string_view stored, std::string_view current) {
    if (!stored.starts_with("win:") || !current.starts_with("win:")) return false;
    const size_t s1 = stored.find(':', 4);
    const size_t c1 = current.find(':', 4);
    if (s1 == std::string_view::npos || c1 == std::string_view::npos) return false;
    if (stored.substr(4, s1 - 4) != current.substr(4, c1 - 4)) return false;
    try {
        const long long s_epoch = std::stoll(std::string(stored.substr(s1 + 1)));
        const long long c_epoch = std::stoll(std::string(current.substr(c1 + 1)));
        return std::llabs(c_epoch - s_epoch) <= 120;
    } catch (...) {
        return false;
    }
}
#else
inline std::string instance_base_socket_path() {
    if (const char* override_sock = std::getenv("AIGIRL_SOCKET_PATH"); override_sock && *override_sock) {
        return override_sock;
    }
    if (const char* runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime) {
        return std::string(runtime) + "/ai_girl.sock";
    }
#ifdef __APPLE__
    if (const char* tmpdir = std::getenv("TMPDIR"); tmpdir && *tmpdir) {
        std::string cand(tmpdir);
        while (cand.size() > 1 && cand.back() == '/') cand.pop_back();
        cand += "/ai_girl.sock";
        if (cand.size() < 96) return cand;
    }
#endif
    return "/tmp/ai_girl_" + std::to_string(getuid()) + ".sock";
}

inline std::string app_instance_lock_path() {
    return instance_base_socket_path() + ".lock";
}

inline std::string monitor_instance_lock_path() {
    return instance_base_socket_path() + ".monitor.lock";
}

inline std::filesystem::path monitor_dismiss_marker_path() {
    return instance_base_socket_path() + ".dismissed";
}

inline std::string current_session_boot_token() {
#ifdef __APPLE__
    struct timeval boottime{};
    size_t len = sizeof(boottime);
    if (sysctlbyname("kern.boottime", &boottime, &len, nullptr, 0) == 0 && boottime.tv_sec > 0) {
        return "macos:" + std::to_string(static_cast<long long>(boottime.tv_sec));
    }
    return "macos:unknown";
#else
    std::string token = "linux:";
    std::ifstream boot_id("/proc/sys/kernel/random/boot_id");
    std::string line;
    if (boot_id && std::getline(boot_id, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
            line.pop_back();
        }
        token += line;
    } else {
        token += "unknown";
    }
    return token;
#endif
}

inline bool boot_tokens_match(std::string_view stored, std::string_view current) {
    return !stored.empty() && stored == current;
}
#endif

inline void mark_monitor_dismissed() {
    const auto path = monitor_dismiss_marker_path();
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    const auto token = current_session_boot_token();
    auto tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) return;
        out << token << '\n';
        out.flush();
        if (!out) {
            out.close();
            std::filesystem::remove(tmp, ec);
            return;
        }
    }
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmp, ec);
    }
#else
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
    }
#endif
}

inline void clear_monitor_dismissed() {
    std::error_code ec;
    std::filesystem::remove(monitor_dismiss_marker_path(), ec);
}

inline bool is_monitor_dismissed() {
    const auto path = monitor_dismiss_marker_path();
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return false;
    std::ifstream in(path);
    std::string stored;
    if (!in || !std::getline(in, stored)) {
        clear_monitor_dismissed();
        return false;
    }
    while (!stored.empty() && (stored.back() == '\r' || stored.back() == '\n' || stored.back() == ' ')) {
        stored.pop_back();
    }
    if (boot_tokens_match(stored, current_session_boot_token())) {
        return true;
    }
    // Stale marker from a previous boot/session — clean it up and re-arm autostart.
    clear_monitor_dismissed();
    return false;
}

class SingleInstanceLock {
public:
    SingleInstanceLock() = default;
    ~SingleInstanceLock() { release(); }

    SingleInstanceLock(const SingleInstanceLock&) = delete;
    SingleInstanceLock& operator=(const SingleInstanceLock&) = delete;

    SingleInstanceLock(SingleInstanceLock&& other) noexcept {
#ifdef _WIN32
        handle_ = other.handle_;
        other.handle_ = nullptr;
#else
        fd_ = other.fd_;
        other.fd_ = -1;
#endif
    }

    SingleInstanceLock& operator=(SingleInstanceLock&& other) noexcept {
        if (this != &other) {
            release();
#ifdef _WIN32
            handle_ = other.handle_;
            other.handle_ = nullptr;
#else
            fd_ = other.fd_;
            other.fd_ = -1;
#endif
        }
        return *this;
    }

    bool acquire_app_lock() {
#ifdef _WIN32
        return acquire_named_mutex(app_instance_mutex_name());
#else
        return acquire_lockfile(app_instance_lock_path());
#endif
    }

    bool acquire_monitor_lock() {
#ifdef _WIN32
        return acquire_named_mutex(monitor_instance_mutex_name());
#else
        return acquire_lockfile(monitor_instance_lock_path());
#endif
    }

    void release() {
#ifdef _WIN32
        if (handle_) {
            ReleaseMutex(handle_);
            CloseHandle(handle_);
            handle_ = nullptr;
        }
#else
        if (fd_ >= 0) {
            flock(fd_, LOCK_UN);
            close(fd_);
            fd_ = -1;
        }
#endif
    }

    bool is_owned() const {
#ifdef _WIN32
        return handle_ != nullptr;
#else
        return fd_ >= 0;
#endif
    }

    static bool is_app_lock_held() {
#ifdef _WIN32
        return is_named_mutex_held(app_instance_mutex_name());
#else
        return is_lockfile_held(app_instance_lock_path());
#endif
    }

    static bool is_monitor_lock_held() {
#ifdef _WIN32
        return is_named_mutex_held(monitor_instance_mutex_name());
#else
        return is_lockfile_held(monitor_instance_lock_path());
#endif
    }

#ifndef _WIN32
    static pid_t monitor_lock_holder_pid() {
        const std::string path = monitor_instance_lock_path();
        if (!is_lockfile_held(path)) return 0;
        std::ifstream f(path);
        long pid = 0;
        if (f >> pid && pid > 0) return static_cast<pid_t>(pid);
        return 0;
    }
#endif

private:
#ifdef _WIN32
    HANDLE handle_{nullptr};

    bool acquire_named_mutex(const std::wstring& name) {
        release();
        HANDLE h = CreateMutexW(nullptr, TRUE, name.c_str());
        if (!h) {
            return GetLastError() != ERROR_ACCESS_DENIED;
        }
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(h);
            return false;
        }
        handle_ = h;
        return true;
    }

    static bool is_named_mutex_held(const std::wstring& name) {
        HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, name.c_str());
        if (h) {
            CloseHandle(h);
            return true;
        }
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
#else
    int fd_{-1};

    bool acquire_lockfile(const std::string& path) {
        release();
        std::error_code ec;
        const std::filesystem::path p(path);
        if (p.has_parent_path()) {
            std::filesystem::create_directories(p.parent_path(), ec);
        }
        int fd = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd < 0) return true;
        if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
            const int err = errno;
            close(fd);
            return !(err == EWOULDBLOCK || err == EAGAIN);
        }
        if (ftruncate(fd, 0) == 0) {
            lseek(fd, 0, SEEK_SET);
            char buf[32];
            const int n = std::snprintf(buf, sizeof(buf), "%ld\n", static_cast<long>(getpid()));
            if (n > 0) {
                [[maybe_unused]] const ssize_t written = write(fd, buf, static_cast<size_t>(n));
            }
        }
        fd_ = fd;
        return true;
    }

    static bool is_lockfile_held(const std::string& path) {
        int fd = open(path.c_str(), O_RDWR | O_CLOEXEC, 0600);
        if (fd < 0) return false;
        if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
            flock(fd, LOCK_UN);
            close(fd);
            return false;
        }
        const bool held = (errno == EWOULDBLOCK || errno == EAGAIN);
        close(fd);
        return held;
    }
#endif
};

} // namespace aigirl
