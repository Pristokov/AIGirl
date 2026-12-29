// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "autostart.hpp"
#include "platform.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <tlhelp32.h>
#include <windows.h>
#elif defined(__APPLE__)
#include "platform/macos/macos_desktop.hpp"
#include <csignal>
#include <libproc.h>
#include <unistd.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace aigirl {
namespace {

namespace fs = std::filesystem;

#ifdef _WIN32
constexpr const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const wchar_t* kRunValue = L"AIGirlMonitor";

fs::path resolve_monitor_executable() {
    std::error_code ec;
    const auto self = current_executable_path();
    if (!self.empty()) {
        const auto monitor = self.parent_path() / "aigirl-monitor.exe";
        if (fs::is_regular_file(monitor, ec)) return monitor;
        return self;
    }
    return {};
}

bool equals_ascii_ci(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        wchar_t ca = a[i];
        wchar_t cb = b[i];
        if (ca >= L'A' && ca <= L'Z') ca = static_cast<wchar_t>(ca - L'A' + L'a');
        if (cb >= L'A' && cb <= L'Z') cb = static_cast<wchar_t>(cb - L'A' + L'a');
        if (ca != cb) return false;
    }
    return true;
}

void start_windows_monitor(const fs::path& exe) {
    if (exe.empty() || !equals_ascii_ci(exe.filename().wstring(), L"aigirl-monitor.exe")) {
        return;
    }
    if (SingleInstanceLock::is_monitor_lock_held()) {
        return;
    }
    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe.c_str(), buf.data(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr,
                       exe.parent_path().c_str(), &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

void stop_windows_monitor_only() {
    // 1. Signal cooperative shutdown event so aigirl-monitor.exe exits cleanly with zero subprocesses.
    if (HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, monitor_stop_event_name().c_str())) {
        SetEvent(ev);
        CloseHandle(ev);
        for (int i = 0; i < 20; ++i) {
            if (!SingleInstanceLock::is_monitor_lock_held()) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
    }

    // 2. Fallback: stop ONLY aigirl-monitor.exe via Win32 API (NEVER ai-girl.exe, NEVER self, ZERO console).
    const DWORD self_pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snap, &entry)) {
        do {
            if (entry.th32ProcessID != self_pid &&
                equals_ascii_ci(entry.szExeFile, L"aigirl-monitor.exe")) {
                if (HANDLE proc = OpenProcess(PROCESS_TERMINATE, FALSE, entry.th32ProcessID)) {
                    TerminateProcess(proc, 0);
                    CloseHandle(proc);
                }
            }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
}
#elif defined(__APPLE__)
fs::path resolve_monitor_executable() {
    std::error_code ec;
    const auto self = current_executable_path();
    if (!self.empty()) {
        const auto monitor = self.parent_path() / "aigirl-monitor";
        if (fs::is_regular_file(monitor, ec) && ::access(monitor.c_str(), X_OK) == 0) {
            return monitor;
        }
        return self;
    }
    return {};
}

void stop_standalone_monitor_only() {
    const pid_t pid = SingleInstanceLock::monitor_lock_holder_pid();
    if (pid <= 0 || pid == getpid()) return;
    char pathbuf[PROC_PIDPATHINFO_MAXSIZE]{};
    if (proc_pidpath(pid, pathbuf, sizeof(pathbuf)) > 0) {
        const auto fname = fs::path(pathbuf).filename().string();
        if (fname.starts_with("aigirl-monitor")) {
            ::kill(pid, SIGTERM);
        }
    }
}
#else
fs::path config_home() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return fs::path(xdg);
    }
    const auto home = user_home_dir();
    return fs::path(home.empty() ? "." : home) / ".config";
}

fs::path systemd_unit_path() {
    return config_home() / "systemd" / "user" / "aigirl-monitor.service";
}

fs::path xdg_autostart_path() {
    return config_home() / "autostart" / "aigirl-monitor.desktop";
}

fs::path resolve_monitor_executable() {
    std::error_code ec;
    const auto self = current_executable_path();
    if (!self.empty()) {
        const auto monitor = self.parent_path() / "aigirl-monitor";
        if (fs::is_regular_file(monitor, ec) && ::access(monitor.c_str(), X_OK) == 0) {
            return monitor;
        }
        return self;
    }
    return {};
}

int run_cmd_quiet(const std::vector<std::string>& args) {
    if (args.empty()) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

bool systemd_user_available() {
    if (const char* xdg_only = std::getenv("AIGIRL_AUTOSTART_XDG_ONLY"); xdg_only && *xdg_only) {
        return false;
    }
    return run_cmd_quiet({"systemctl", "--user", "show-environment"}) == 0;
}

// Ensures an existing aigirl-monitor.service unit has KillMode=process and reloads systemd
// BEFORE stopping it. Without KillMode=process, systemd's default KillMode=control-group
// sends SIGTERM to every process in the cgroup — including the running ai-girl companion!
void ensure_unit_killmode_process(const fs::path& unit) {
    std::ifstream in(unit);
    if (!in) return;
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string content = ss.str();
    in.close();

    if (content.find("KillMode=process") != std::string::npos) {
        return;
    }

    // Replace any existing KillMode=... line or insert KillMode=process right after [Service].
    const size_t km_pos = content.find("KillMode=");
    if (km_pos != std::string::npos) {
        const size_t line_end = content.find('\n', km_pos);
        const size_t replace_len = (line_end == std::string::npos) ? (content.size() - km_pos) : (line_end - km_pos);
        content.replace(km_pos, replace_len, "KillMode=process");
    } else if (const size_t svc_pos = content.find("[Service]"); svc_pos != std::string::npos) {
        const size_t line_end = content.find('\n', svc_pos);
        if (line_end != std::string::npos) {
            content.insert(line_end + 1, "KillMode=process\n");
        } else {
            content += "\nKillMode=process\n";
        }
    } else {
        return;
    }

    std::ofstream out(unit, std::ios::trunc);
    if (!out) return;
    out << content;
    out.close();
    run_cmd_quiet({"systemctl", "--user", "daemon-reload"});
}

void stop_standalone_monitor_only() {
    const pid_t pid = SingleInstanceLock::monitor_lock_holder_pid();
    if (pid <= 0 || pid == getpid()) return;
    std::ifstream comm("/proc/" + std::to_string(pid) + "/comm");
    std::string name;
    if (!std::getline(comm, name)) return;
    if (name.starts_with("aigirl-monitor")) {
        ::kill(pid, SIGTERM);
    }
}

std::string escape_systemd_exec(const std::string& path) {
    std::string out;
    out.reserve(path.size() + 2);
    out.push_back('"');
    for (char c : path) {
        if (c == '\\' || c == '"') out.push_back('\\');
        else if (c == '%') out.push_back('%');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string escape_desktop_exec(const std::string& path) {
    bool need_quotes = false;
    for (char c : path) {
        if (c == ' ' || c == '\t' || c == '"' || c == '$' || c == '`') {
            need_quotes = true;
            break;
        }
    }
    std::string out;
    if (need_quotes) out.push_back('"');
    for (char c : path) {
        if (need_quotes && (c == '\\' || c == '"' || c == '$' || c == '`')) out.push_back('\\');
        if (c == '%') out += "%%";
        else out.push_back(c);
    }
    if (need_quotes) out.push_back('"');
    return out;
}
#endif

} // namespace

bool is_autostart_enabled() {
#ifdef _WIN32
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    const bool exists = RegQueryValueExW(key, kRunValue, nullptr, &type, nullptr, &size) == ERROR_SUCCESS && size > 0;
    RegCloseKey(key);
    return exists;
#elif defined(__APPLE__)
    return macos_is_autostart_enabled();
#else
    std::error_code ec;
    const auto xdg = xdg_autostart_path();
    if (fs::is_regular_file(xdg, ec)) {
        std::ifstream f(xdg);
        std::string line;
        bool hidden = false;
        while (std::getline(f, line)) {
            if (line == "Hidden=true" || line == "X-GNOME-Autostart-enabled=false") hidden = true;
        }
        if (!hidden) return true;
    }

    const auto unit = systemd_unit_path();
    if (fs::is_regular_file(unit, ec)) {
        if (systemd_user_available()) {
            return run_cmd_quiet({"systemctl", "--user", "is-enabled", "aigirl-monitor.service"}) == 0;
        }
        return true;
    }
    return false;
#endif
}

bool set_autostart_enabled(bool enabled, std::string* status_out) {
    auto set_status = [&](const std::string& msg) {
        if (status_out) *status_out = msg;
    };
#ifdef _WIN32
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        set_status("Не удалось открыть реестр автозапуска.");
        return false;
    }
    if (!enabled) {
        const LONG rc = RegDeleteValueW(key, kRunValue);
        // Also remove any stale legacy Run values so duplicates cannot return on next logon.
        RegDeleteValueW(key, L"AIGirl");
        RegDeleteValueW(key, L"AIGirlCompanion");
        RegCloseKey(key);
        stop_windows_monitor_only();
        set_status("Автозапуск отключён.");
        return rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND;
    }
    const auto exe = resolve_monitor_executable();
    if (exe.empty()) {
        RegCloseKey(key);
        set_status("Не найден исполняемый файл AIGirl.");
        return false;
    }
    const std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    const LONG rc = RegSetValueExW(
        key, kRunValue, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(cmd.c_str()),
        static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    RegDeleteValueW(key, L"AIGirl");
    RegDeleteValueW(key, L"AIGirlCompanion");
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) {
        set_status("Не удалось записать автозапуск в реестр.");
        return false;
    }
    start_windows_monitor(exe);
    set_status("Автозапуск включён.");
    return true;
#elif defined(__APPLE__)
    if (!enabled) {
        const bool ok = macos_set_autostart_enabled(false, "", status_out);
        stop_standalone_monitor_only();
        return ok;
    }
    const auto monitor = resolve_monitor_executable();
    return macos_set_autostart_enabled(true, monitor.string(), status_out);
#else
    std::error_code ec;
    const auto unit = systemd_unit_path();
    const auto xdg = xdg_autostart_path();

    if (!enabled) {
        if (systemd_user_available() && fs::exists(unit, ec)) {
            // Patch KillMode=process + daemon-reload first so stopping aigirl-monitor.service
            // ONLY terminates aigirl-monitor and NEVER kills the running ai-girl app!
            ensure_unit_killmode_process(unit);
            run_cmd_quiet({"systemctl", "--user", "disable", "--now", "aigirl-monitor.service"});
            fs::remove(unit, ec);
            run_cmd_quiet({"systemctl", "--user", "daemon-reload"});
        } else {
            fs::remove(unit, ec);
        }
        fs::remove(xdg, ec);
        stop_standalone_monitor_only();
        set_status("Автозапуск отключён.");
        return true;
    }

    const auto monitor = resolve_monitor_executable();
    if (monitor.empty()) {
        set_status("Не найден исполняемый файл aigirl-monitor.");
        return false;
    }

    if (systemd_user_available()) {
        fs::create_directories(unit.parent_path(), ec);
        if (ec) {
            set_status("Не удалось создать папку systemd/user.");
            return false;
        }
        {
            std::ofstream out(unit, std::ios::trunc);
            if (!out) {
                set_status("Не удалось записать службу автозапуска.");
                return false;
            }
            out << "[Unit]\n"
                << "Description=Start AIGirl when Antigravity or Codex IDE/CLI is running\n"
                << "After=graphical-session.target\n\n"
                << "[Service]\n"
                << "Type=simple\n"
                << "KillMode=process\n"
                << "ExecStart=" << escape_systemd_exec(monitor.string()) << "\n"
                << "Restart=on-failure\n"
                << "RestartSec=2\n\n"
                << "[Install]\n"
                << "WantedBy=default.target\n";
        }
        // Remove any duplicate XDG autostart desktop entry.
        fs::remove(xdg, ec);

        std::vector<std::string> import_cmd = {"systemctl", "--user", "import-environment"};
        for (const char* key : {"WAYLAND_DISPLAY", "DISPLAY", "XDG_CURRENT_DESKTOP",
                                "XDG_SESSION_DESKTOP", "HYPRLAND_INSTANCE_SIGNATURE",
                                "NIRI_SOCKET", "SWAYSOCK"}) {
            if (const char* val = std::getenv(key); val && *val) {
                import_cmd.emplace_back(key);
            }
        }
        if (import_cmd.size() > 3) {
            run_cmd_quiet(import_cmd);
        }
        run_cmd_quiet({"systemctl", "--user", "daemon-reload"});
        const int en_rc = run_cmd_quiet({"systemctl", "--user", "enable", "aigirl-monitor.service"});
        run_cmd_quiet({"systemctl", "--user", "restart", "aigirl-monitor.service"});
        if (en_rc != 0) {
            set_status("Не удалось активировать службу автозапуска systemd.");
            return false;
        }
        set_status("Автозапуск включён (systemd).");
        return true;
    }

    // Fallback: XDG Autostart desktop entry (for non-systemd Linux sessions).
    fs::create_directories(xdg.parent_path(), ec);
    if (ec) {
        set_status("Не удалось создать папку ~/.config/autostart.");
        return false;
    }
    {
        std::ofstream out(xdg, std::ios::trunc);
        if (!out) {
            set_status("Не удалось записать файл автозапуска.");
            return false;
        }
        out << "[Desktop Entry]\n"
            << "Type=Application\n"
            << "Name=AIGirl Monitor\n"
            << "Comment=Start AIGirl when Antigravity or Codex is running\n"
            << "Exec=" << escape_desktop_exec(monitor.string()) << "\n"
            << "Terminal=false\n"
            << "NoDisplay=true\n"
            << "X-GNOME-Autostart-enabled=true\n";
    }
    set_status("Автозапуск включён (XDG Autostart).");
    return true;
#endif
}

} // namespace aigirl
