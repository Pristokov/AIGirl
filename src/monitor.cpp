// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "autostart.hpp"
#include "binding.hpp"
#include "hyprland.hpp"
#include "platform.hpp"
#include "process.hpp"

#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <spawn.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif
namespace {

volatile sig_atomic_t running = 1;
void stop(int) { running = 0; }

#ifdef _WIN32
bool companion_alive() {
    if (aigirl::SingleInstanceLock::is_app_lock_held()) {
        return true;
    }
    std::string path;
    if (const char* override_sock = std::getenv("AIGIRL_SOCKET_PATH"); override_sock && *override_sock) {
        path = override_sock;
    } else {
        std::string user = "user";
        if (const char* u = std::getenv("USERNAME"); u && *u) {
            user.clear();
            for (const char* p = u; *p; ++p) {
                const unsigned char c = static_cast<unsigned char>(*p);
                user.push_back(std::isalnum(c) ? static_cast<char>(c) : '_');
            }
            if (user.empty()) user = "user";
        }
        path = "\\\\.\\pipe\\AIGirl_" + user;
    }
    return WaitNamedPipeW(aigirl::utf8_to_wide(path).c_str(), 50) != 0 || GetLastError() == ERROR_PIPE_BUSY;
}

void refresh_desktop_environment() {}

bool config_explicitly_disables_watch() {
    std::ifstream file(aigirl::get_config_path());
    if (!file) return false;
    auto parsed = nlohmann::json::parse(file, nullptr, false);
    if (!parsed.is_object()) return false;
    const auto it = parsed.find("watch_environment");
    return it != parsed.end() && it->is_boolean() && !it->get<bool>();
}

bool launch(const std::string& pet, bool watch_mode) {
    const std::wstring arg = watch_mode ? L" --watch" : L" --no-welcome";
    std::wstring cmd = L"\"" + aigirl::utf8_to_wide(pet) + L"\"" + arg;
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
#else
bool companion_alive() {
    if (aigirl::SingleInstanceLock::is_app_lock_held()) {
        return true;
    }
    int fd = aigirl::create_unix_socket(true);
    if (fd < 0) return false;
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const std::string path = aigirl::instance_base_socket_path();
    if (path.size() >= sizeof(address.sun_path)) {
        close(fd);
        return false;
    }
    std::strncpy(address.sun_path, path.c_str(), sizeof(address.sun_path) - 1);
    bool alive = connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 || errno == EAGAIN;
    close(fd);
    return alive;
}

void refresh_desktop_environment() {
#ifdef __APPLE__
    aigirl::macos_enrich_gui_path();
#else
    namespace fs = std::filesystem;
    const char* configured = std::getenv("XDG_RUNTIME_DIR");
    fs::path runtime = (configured && *configured) ? configured : "/run/user/" + std::to_string(getuid());
    setenv("XDG_RUNTIME_DIR", runtime.c_str(), 1);
    std::error_code ec;
    const char* display = std::getenv("WAYLAND_DISPLAY");
    if (!display || !*display || !fs::is_socket(runtime / display, ec)) {
        ec.clear();
        fs::directory_iterator it(runtime, ec), end;
        while (!ec && it != end) {
            if (it->path().filename().string().starts_with("wayland-") && it->is_socket(ec)) {
                setenv("WAYLAND_DISPLAY", it->path().filename().c_str(), 1);
                break;
            }
            ec.clear();
            it.increment(ec);
        }
    }
    const char* signature = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    ec.clear();
    if (!signature || !*signature || !fs::is_socket(runtime / "hypr" / signature / ".socket.sock", ec)) {
        ec.clear();
        fs::directory_iterator it(runtime / "hypr", ec), end;
        while (!ec && it != end) {
            if (fs::is_socket(it->path() / ".socket.sock", ec)) {
                setenv("HYPRLAND_INSTANCE_SIGNATURE", it->path().filename().c_str(), 1);
                break;
            }
            ec.clear();
            it.increment(ec);
        }
    }
    const char* niri_sock = std::getenv("NIRI_SOCKET");
    ec.clear();
    if (!niri_sock || !*niri_sock || !fs::is_socket(niri_sock, ec)) {
        ec.clear();
        fs::directory_iterator it(runtime, ec), end;
        while (!ec && it != end) {
            const auto name = it->path().filename().string();
            if (name.starts_with("niri.") && name.ends_with(".sock") && it->is_socket(ec)) {
                setenv("NIRI_SOCKET", it->path().c_str(), 1);
                break;
            }
            ec.clear();
            it.increment(ec);
        }
    }
    const char* sway_sock = std::getenv("SWAYSOCK");
    ec.clear();
    if (!sway_sock || !*sway_sock || !fs::is_socket(sway_sock, ec)) {
        ec.clear();
        fs::directory_iterator it(runtime, ec), end;
        while (!ec && it != end) {
            const auto name = it->path().filename().string();
            if (name.starts_with("sway-ipc.") && name.ends_with(".sock") && it->is_socket(ec)) {
                setenv("SWAYSOCK", it->path().c_str(), 1);
                break;
            }
            ec.clear();
            it.increment(ec);
        }
    }
#endif
}

bool config_explicitly_disables_watch() {
    std::ifstream file(aigirl::get_config_path());
    if (!file) return false;
    auto parsed = nlohmann::json::parse(file, nullptr, false);
    if (!parsed.is_object()) return false;
    const auto it = parsed.find("watch_environment");
    return it != parsed.end() && it->is_boolean() && !it->get<bool>();
}

bool launch(const std::string& pet, bool watch_mode) {
    refresh_desktop_environment();
    pid_t child;
    std::string flag = watch_mode ? "--watch" : "--no-welcome";
    char* args[] = {const_cast<char*>(pet.c_str()), const_cast<char*>(flag.c_str()), nullptr};
    int error = posix_spawn(&child, pet.c_str(), nullptr, nullptr, args, environ);
    if (error) std::cerr << "AIGirl launch failed: " << std::strerror(error) << '\n';
    return error == 0;
}
#endif

bool should_trigger(const aigirl::AppConfig& cfg, const std::filesystem::path& proc_root) {
    const auto procs = aigirl::detect_processes(proc_root, aigirl::current_process_id());
    switch (cfg.target) {
        case aigirl::BindingTarget::ANTIGRAVITY_APP: return procs.antigravity_app;
        case aigirl::BindingTarget::ANTIGRAVITY_CLI: return procs.antigravity_cli;
        case aigirl::BindingTarget::CODEX_APP: return procs.codex_app;
        case aigirl::BindingTarget::CODEX_CLI: return procs.codex_cli;
        case aigirl::BindingTarget::CLAUDE_CLI: return procs.claude_cli;
        case aigirl::BindingTarget::DEEPSEEK_HARNESS: return procs.deepseek_harness;
        case aigirl::BindingTarget::BOUND_WINDOW:
            if (proc_root == "/proc") {
                refresh_desktop_environment();
                aigirl::HyprlandIPC hypr;
                if (hypr.available()) {
                    return hypr.find_window(cfg.window).has_value();
                }
            }
            return aigirl::is_window_class_running(cfg.window.wm_class, proc_root);
        case aigirl::BindingTarget::AUTO:
            return (cfg.track_antigravity_app && procs.antigravity_app) ||
                   (cfg.track_antigravity_cli && procs.antigravity_cli) ||
                   (cfg.track_codex_app && procs.codex_app) ||
                   (cfg.track_codex_cli && procs.codex_cli) ||
                   (cfg.track_claude_cli && procs.claude_cli) ||
                   (cfg.track_deepseek_harness && procs.deepseek_harness);
    }
    return procs.has_any();
}

} // namespace

int main(int argc, char** argv) {
    const auto self = aigirl::current_executable_path();
#ifdef _WIN32
    auto pet = aigirl::path_utf8(self.parent_path() / "ai-girl.exe");
#elif defined(__APPLE__)
    std::string pet;
    {
        std::error_code pet_ec;
        const auto mac_app_bin = self.parent_path() / "AIGirl";
        if (std::filesystem::is_regular_file(mac_app_bin, pet_ec)) {
            pet = mac_app_bin.string();
        } else {
            pet = (self.parent_path() / "ai-girl").string();
        }
    }
#else
    auto pet = (self.parent_path() / "ai-girl").string();
#endif
    std::filesystem::path proc_root = "/proc";
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--pet" && i + 1 < argc) pet = argv[++i];
        else if (arg == "--proc-root" && i + 1 < argc) proc_root = argv[++i];
        else { std::cerr << "Usage: aigirl-monitor [--pet FILE] [--proc-root DIR]\n"; return 1; }
    }

    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
    refresh_desktop_environment();
#endif

    aigirl::SingleInstanceLock monitor_lock;
    if (!monitor_lock.acquire_monitor_lock()) {
        return 0;
    }

#ifdef _WIN32
    HANDLE stop_event = CreateEventW(nullptr, TRUE, FALSE, aigirl::monitor_stop_event_name().c_str());
    if (stop_event) ResetEvent(stop_event);
#endif

    struct CachedConfig {
        std::filesystem::file_time_type mtime{};
        std::uintmax_t size{0};
        bool exists{false};
        bool loaded{false};
        aigirl::AppConfig cfg{};
        bool watch_disabled{false};
    } cached_cfg;

    auto refresh_cached_config = [&]() {
        const auto cfg_path = aigirl::get_config_path();
        std::error_code ec;
        const bool exists = std::filesystem::is_regular_file(cfg_path, ec);
        std::filesystem::file_time_type mt{};
        std::uintmax_t sz = 0;
        if (exists) {
            mt = std::filesystem::last_write_time(cfg_path, ec);
            if (ec) mt = {};
            ec.clear();
            sz = std::filesystem::file_size(cfg_path, ec);
            if (ec) sz = 0;
        }
        if (cached_cfg.loaded && cached_cfg.exists == exists &&
            cached_cfg.mtime == mt && cached_cfg.size == sz) {
            return;
        }
        cached_cfg.exists = exists;
        cached_cfg.mtime = mt;
        cached_cfg.size = sz;
        cached_cfg.loaded = true;
        cached_cfg.cfg = aigirl::load_config();
        cached_cfg.watch_disabled = exists && config_explicitly_disables_watch();
    };

    auto next_launch = std::chrono::steady_clock::time_point::min();
    bool had_active_or_unchecked = true;
    bool dismissed_cached = false;
    while (running) {
#ifndef _WIN32
        while (waitpid(-1, nullptr, WNOHANG) > 0) {}
#endif
        refresh_cached_config();
        const auto& cfg = cached_cfg.cfg;
        const bool active = should_trigger(cfg, proc_root);
        auto now = std::chrono::steady_clock::now();
        const bool alive = active && companion_alive();
        if (!active) {
            if (had_active_or_unchecked) {
                aigirl::clear_monitor_dismissed();
                had_active_or_unchecked = false;
            }
            dismissed_cached = false;
            next_launch = std::chrono::steady_clock::time_point::min();
        } else if (alive) {
            had_active_or_unchecked = true;
            dismissed_cached = false;
            next_launch = std::chrono::steady_clock::time_point::min();
        } else if (dismissed_cached || aigirl::is_monitor_dismissed()) {
            had_active_or_unchecked = true;
            dismissed_cached = true;
            next_launch = std::chrono::steady_clock::time_point::min();
        } else if (now >= next_launch) {
            had_active_or_unchecked = true;
            const bool watch_mode = !cached_cfg.watch_disabled;
            if (launch(pet, watch_mode)) std::cerr << "AI environment detected; AIGirl companion started\n";
            next_launch = now + std::chrono::seconds(5);
        }
        const int sleep_ms = (active && !dismissed_cached) ? 500 : 1000;
#ifdef _WIN32
        if (stop_event) {
            if (WaitForSingleObject(stop_event, static_cast<DWORD>(sleep_ms)) == WAIT_OBJECT_0) break;
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
        }
#else
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
#endif
    }
#ifdef _WIN32
    if (stop_event) CloseHandle(stop_event);
#endif
}
