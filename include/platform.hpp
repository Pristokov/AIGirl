// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <cctype>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <string>
#include <sys/types.h>
#include <vector>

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
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace aigirl {

#ifdef _WIN32
inline std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

inline std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}
#endif

inline std::string path_utf8(const std::filesystem::path& path) {
#ifdef _WIN32
    return wide_to_utf8(path.wstring());
#else
    return path.string();
#endif
}

inline std::filesystem::path utf8_to_path(const std::string& s) {
#ifdef _WIN32
    return std::filesystem::path(utf8_to_wide(s));
#else
    return std::filesystem::path(s);
#endif
}

inline std::filesystem::path current_executable_path() {
#ifdef _WIN32
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0 || n >= buf.size()) return {};
    buf.resize(n);
    std::error_code ec;
    auto canonical = std::filesystem::canonical(std::filesystem::path(buf), ec);
    return ec ? std::filesystem::path(buf) : canonical;
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size == 0) return {};
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
    buf.resize(std::char_traits<char>::length(buf.c_str()));
    std::error_code ec;
    auto canonical = std::filesystem::canonical(std::filesystem::path(buf), ec);
    return ec ? std::filesystem::path(buf) : canonical;
#else
    std::error_code ec;
    auto exe = std::filesystem::canonical("/proc/self/exe", ec);
    return ec ? std::filesystem::path{} : exe;
#endif
}

// Returns <App>.app/Contents/Resources when running inside a macOS .app bundle, or empty otherwise.
inline std::filesystem::path macos_bundle_resources_dir() {
#ifdef __APPLE__
    const auto exe = current_executable_path();
    if (!exe.empty()) {
        const auto macos_dir = exe.parent_path();
        const auto contents_dir = macos_dir.parent_path();
        if (macos_dir.filename() == "MacOS" && contents_dir.filename() == "Contents") {
            const auto res = contents_dir / "Resources";
            std::error_code ec;
            if (std::filesystem::is_directory(res, ec)) {
                return res;
            }
        }
    }
#endif
    return {};
}

// Returns <App>.app when running inside a macOS .app bundle, or empty otherwise.
inline std::filesystem::path macos_app_bundle_path() {
#ifdef __APPLE__
    const auto exe = current_executable_path();
    if (!exe.empty()) {
        const auto macos_dir = exe.parent_path();
        const auto contents_dir = macos_dir.parent_path();
        const auto bundle_dir = contents_dir.parent_path();
        if (macos_dir.filename() == "MacOS" &&
            contents_dir.filename() == "Contents" &&
            bundle_dir.extension() == ".app") {
            return bundle_dir;
        }
    }
#endif
    return {};
}

inline std::string user_home_dir() {
#ifdef _WIN32
    if (const char* p = std::getenv("USERPROFILE"); p && *p) return p;
    const char* drive = std::getenv("HOMEDRIVE");
    const char* path = std::getenv("HOMEPATH");
    if (drive && *drive && path && *path) return std::string(drive) + path;
    if (const char* h = std::getenv("HOME"); h && *h) return h;
    return ".";
#else
    if (const char* h = std::getenv("HOME"); h && *h) return h;
    return ".";
#endif
}

inline std::filesystem::path macos_app_support_dir() {
    return utf8_to_path(user_home_dir()) / "Library" / "Application Support" / "AIGirl";
}

// GUI .app bundles on macOS inherit a minimal PATH (/usr/bin:/bin:/usr/sbin:/sbin).
// Append standard Homebrew (Apple Silicon + Intel) and user CLI directories if missing.
inline void macos_enrich_gui_path() {
#ifdef __APPLE__
    const char* raw_path = std::getenv("PATH");
    std::string current = (raw_path && *raw_path) ? raw_path : "/usr/bin:/bin:/usr/sbin:/sbin";
    const std::string home = user_home_dir();
    const std::vector<std::string> extras = {
        "/opt/homebrew/bin",
        "/opt/homebrew/sbin",
        "/usr/local/bin",
        "/usr/local/sbin",
        home + "/.local/bin",
        home + "/.cargo/bin",
        home + "/.npm-global/bin",
        home + "/.volta/bin",
        home + "/.gemini/antigravity/bin",
        home + "/.gemini/antigravity-cli/bin"
    };
    auto contains_dir = [&](const std::string& dir) {
        size_t pos = 0;
        while (pos <= current.size()) {
            size_t next = current.find(':', pos);
            const std::string_view entry(
                current.data() + pos,
                next == std::string::npos ? (current.size() - pos) : (next - pos));
            if (entry == dir) return true;
            if (next == std::string::npos) break;
            pos = next + 1;
        }
        return false;
    };
    bool modified = false;
    std::error_code ec;
    for (const auto& dir : extras) {
        if (!dir.empty() && !contains_dir(dir) && std::filesystem::is_directory(dir, ec)) {
            if (!current.empty()) current.push_back(':');
            current += dir;
            modified = true;
        }
    }
    if (modified) {
        ::setenv("PATH", current.c_str(), 1);
    }
#endif
}

inline time_t utc_timegm(std::tm* tm_val) {
#ifdef _WIN32
    return _mkgmtime(tm_val);
#else
    return timegm(tm_val);
#endif
}

inline pid_t current_process_id() {
#ifdef _WIN32
    return static_cast<pid_t>(GetCurrentProcessId());
#else
    return getpid();
#endif
}

inline bool is_file_executable(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return false;
#ifdef _WIN32
    const auto ext = path.extension().string();
    std::string low = ext;
    for (auto& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return low == ".exe" || low == ".cmd" || low == ".bat" || low == ".com";
#else
    return ::access(path.c_str(), X_OK) == 0;
#endif
}

#ifndef _WIN32

#ifdef MSG_NOSIGNAL
inline constexpr int kMsgNoSignal = MSG_NOSIGNAL;
#else
inline constexpr int kMsgNoSignal = 0;
#endif

inline bool set_fd_cloexec(int fd) {
    if (fd < 0) return false;
    const int flags = ::fcntl(fd, F_GETFD);
    if (flags < 0) return false;
    return ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == 0;
}

inline bool set_fd_nonblock(int fd) {
    if (fd < 0) return false;
    const int flags = ::fcntl(fd, F_GETFL);
    if (flags < 0) return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

inline void set_socket_nosigpipe(int fd) {
#ifdef SO_NOSIGPIPE
    if (fd >= 0) {
        int one = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    }
#else
    (void)fd;
#endif
}

inline bool create_pipe_cloexec(int fds[2], bool nonblock = false) {
#if defined(__linux__)
    int flags = O_CLOEXEC;
    if (nonblock) flags |= O_NONBLOCK;
    return ::pipe2(fds, flags) == 0;
#else
    if (::pipe(fds) != 0) return false;
    if (!set_fd_cloexec(fds[0]) || !set_fd_cloexec(fds[1]) ||
        (nonblock && (!set_fd_nonblock(fds[0]) || !set_fd_nonblock(fds[1])))) {
        ::close(fds[0]);
        ::close(fds[1]);
        fds[0] = fds[1] = -1;
        return false;
    }
    return true;
#endif
}

inline int create_unix_socket(bool nonblock = false) {
#if defined(__linux__) && defined(SOCK_CLOEXEC)
    int type = SOCK_STREAM | SOCK_CLOEXEC;
    if (nonblock) type |= SOCK_NONBLOCK;
    return ::socket(AF_UNIX, type, 0);
#else
    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (!set_fd_cloexec(fd) || (nonblock && !set_fd_nonblock(fd))) {
        ::close(fd);
        return -1;
    }
    set_socket_nosigpipe(fd);
    return fd;
#endif
}

inline bool create_unix_socketpair(int pair[2]) {
#if defined(__linux__) && defined(SOCK_CLOEXEC)
    return ::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0;
#else
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) return false;
    if (!set_fd_cloexec(pair[0]) || !set_fd_cloexec(pair[1])) {
        ::close(pair[0]);
        ::close(pair[1]);
        pair[0] = pair[1] = -1;
        return false;
    }
    set_socket_nosigpipe(pair[0]);
    set_socket_nosigpipe(pair[1]);
    return true;
#endif
}

inline int accept_cloexec(int server_fd) {
#if defined(__linux__) && defined(SOCK_CLOEXEC)
    return ::accept4(server_fd, nullptr, nullptr, SOCK_CLOEXEC);
#else
    int fd = ::accept(server_fd, nullptr, nullptr);
    if (fd < 0) return -1;
    set_fd_cloexec(fd);
    set_socket_nosigpipe(fd);
    return fd;
#endif
}

#endif // !_WIN32

} // namespace aigirl
