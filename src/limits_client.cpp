// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "limits_client.hpp"
#include "platform.hpp"
#include <algorithm>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <tlhelp32.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif
namespace aigirl {
namespace {
double clock_seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

#ifdef _WIN32
std::wstring quote_win_arg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    for (auto it = arg.begin();; ++it) {
        size_t backslashes = 0;
        while (it != arg.end() && *it == L'\\') { ++it; ++backslashes; }
        if (it == arg.end()) {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (*it == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(*it);
        }
    }
    out.push_back(L'"');
    return out;
}

bool spawn_win_process(const std::string& exe, const std::vector<std::string>& args,
                       HANDLE h_stdin, HANDLE h_stdout, HANDLE h_stderr,
                       HANDLE& out_proc, HANDLE& out_job, pid_t& out_pid) {
    out_proc = nullptr;
    out_job = nullptr;
    out_pid = -1;

    const std::wstring exe_w = utf8_to_wide(exe);
    std::wstring cmdline = quote_win_arg(exe_w);
    for (const auto& a : args) {
        cmdline.push_back(L' ');
        cmdline += quote_win_arg(utf8_to_wide(a));
    }

    // If executable is a .cmd/.bat script, run through full System32\cmd.exe /d /c
    std::wstring app_name;
    std::string low = exe;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (low.ends_with(".cmd") || low.ends_with(".bat")) {
        wchar_t sys_dir[MAX_PATH]{};
        const UINT len = GetSystemDirectoryW(sys_dir, MAX_PATH);
        app_name = (len > 0 && len < MAX_PATH) ? (std::wstring(sys_dir, len) + L"\\cmd.exe") : L"cmd.exe";
        cmdline = quote_win_arg(app_name) + L" /d /c \"" + cmdline + L"\"";
    } else if (exe.find('/') != std::string::npos || exe.find('\\') != std::string::npos) {
        app_name = exe_w;
    }

    // Ensure every stdio handle passed to the child is valid and inheritable so no console is created.
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE owned_nul_in = INVALID_HANDLE_VALUE;
    HANDLE owned_nul_out = INVALID_HANDLE_VALUE;
    auto close_owned_nul = [&]() {
        if (owned_nul_in != INVALID_HANDLE_VALUE) CloseHandle(owned_nul_in);
        if (owned_nul_out != INVALID_HANDLE_VALUE) CloseHandle(owned_nul_out);
    };
    if (!h_stdin || h_stdin == INVALID_HANDLE_VALUE) {
        owned_nul_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        h_stdin = owned_nul_in;
    }
    if (!h_stdout || h_stdout == INVALID_HANDLE_VALUE || !h_stderr || h_stderr == INVALID_HANDLE_VALUE) {
        owned_nul_out = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        if (!h_stdout || h_stdout == INVALID_HANDLE_VALUE) h_stdout = owned_nul_out;
        if (!h_stderr || h_stderr == INVALID_HANDLE_VALUE) h_stderr = owned_nul_out;
    }

    std::vector<wchar_t> cmd_buf(cmdline.begin(), cmdline.end());
    cmd_buf.push_back(L'\0');

    PROCESS_INFORMATION pi{};
    const DWORD base_flags = CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | CREATE_SUSPENDED;
    BOOL ok = FALSE;

#ifdef PROC_THREAD_ATTRIBUTE_HANDLE_LIST
    std::vector<HANDLE> inherit_list;
    auto push_unique_handle = [&](HANDLE h) {
        if (!h || h == INVALID_HANDLE_VALUE) return;
        if (std::find(inherit_list.begin(), inherit_list.end(), h) == inherit_list.end()) {
            inherit_list.push_back(h);
        }
    };
    push_unique_handle(h_stdin);
    push_unique_handle(h_stdout);
    push_unique_handle(h_stderr);

    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    if (attr_size > 0 && !inherit_list.empty()) {
        std::vector<unsigned char> attr_buf(attr_size);
        auto* attr_list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
        if (InitializeProcThreadAttributeList(attr_list, 1, 0, &attr_size)) {
            if (UpdateProcThreadAttribute(attr_list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                          inherit_list.data(), inherit_list.size() * sizeof(HANDLE),
                                          nullptr, nullptr)) {
                STARTUPINFOEXW siex{};
                siex.StartupInfo.cb = sizeof(siex);
                siex.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
                siex.StartupInfo.wShowWindow = SW_HIDE;
                siex.StartupInfo.hStdInput = h_stdin;
                siex.StartupInfo.hStdOutput = h_stdout;
                siex.StartupInfo.hStdError = h_stderr;
                siex.lpAttributeList = attr_list;
                ok = CreateProcessW(app_name.empty() ? nullptr : app_name.c_str(),
                                    cmd_buf.data(), nullptr, nullptr, TRUE,
                                    base_flags | EXTENDED_STARTUPINFO_PRESENT,
                                    nullptr, nullptr, &siex.StartupInfo, &pi);
            }
            DeleteProcThreadAttributeList(attr_list);
        }
    }
#endif
    if (!ok) {
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdInput = h_stdin;
        si.hStdOutput = h_stdout;
        si.hStdError = h_stderr;
        ok = CreateProcessW(app_name.empty() ? nullptr : app_name.c_str(),
                            cmd_buf.data(), nullptr, nullptr, TRUE,
                            base_flags, nullptr, nullptr, &si, &pi);
    }

    close_owned_nul();
    if (!ok) return false;

    // Put the spawned process into a Job Object with KILL_ON_JOB_CLOSE so stopping/exiting
    // kills the entire process tree (e.g., cmd.exe -> node.exe -> codex.exe) with zero orphans.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli)) &&
            AssignProcessToJobObject(job, pi.hProcess)) {
            out_job = job;
        } else {
            CloseHandle(job);
        }
    }

    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    out_proc = pi.hProcess;
    out_pid = static_cast<pid_t>(pi.dwProcessId);
    return true;
}
#else
bool move_above_stdio(int& fd) {
    if (fd > STDERR_FILENO) return true;
    const int duped = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    if (duped < 0) return false;
    close(fd);
    fd = duped;
    return true;
}

void set_nonblocking(int fd) {
    const int flags = fcntl(fd, F_GETFL);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

void terminate_and_reap_blocking(pid_t& child) {
    if (child <= 0) return;
    kill(child, SIGTERM);
    for (int i = 0; i < 10; ++i) {
        const pid_t res = waitpid(child, nullptr, WNOHANG);
        if (res == child || (res < 0 && errno == ECHILD)) {
            child = -1;
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    kill(child, SIGKILL);
    while (true) {
        const pid_t res = waitpid(child, nullptr, 0);
        if (res == child || (res < 0 && errno != EINTR)) break;
    }
    child = -1;
}
#endif

bool is_real_codex_binary(const std::filesystem::path& candidate) {
    std::error_code ec;
    auto resolved = std::filesystem::canonical(candidate, ec);
    const auto& target = ec ? candidate : resolved;
    if (!is_file_executable(target)) return false;
    const auto name = target.filename().string();
    return name.find("wrapper") == std::string::npos;
}

#ifdef _WIN32
std::string find_running_codex_exe(bool allow_windows_apps) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return "";
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    std::string found;
    if (Process32FirstW(snap, &pe)) {
        do {
            std::string name = wide_to_utf8(pe.szExeFile);
            std::transform(name.begin(), name.end(), name.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (name != "codex.exe") continue;
            HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
            if (!hp) continue;
            std::wstring full(1024, L'\0');
            DWORD sz = static_cast<DWORD>(full.size());
            if (QueryFullProcessImageNameW(hp, 0, full.data(), &sz)) {
                full.resize(sz);
                std::string path = wide_to_utf8(full);
                std::string path_l = path;
                std::transform(path_l.begin(), path_l.end(), path_l.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                const bool is_winapps = path_l.find("\\windowsapps\\") != std::string::npos;
                if (path_l.find("wrapper") == std::string::npos && (allow_windows_apps || !is_winapps)) {
                    found = std::move(path);
                    CloseHandle(hp);
                    break;
                }
            }
            CloseHandle(hp);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}
#endif

bool is_real_agy_binary(const std::filesystem::path& candidate) {
    std::error_code ec;
    auto resolved = std::filesystem::canonical(candidate, ec);
    if (ec || !is_file_executable(resolved)) return false;
    const auto name = resolved.filename().string();
    return name.find("wrapper") == std::string::npos;
}

std::optional<nlohmann::json> parse_agy_usage(const std::string& output) {
    const auto first = output.find('{');
    const auto last = output.rfind('}');
    if (first == std::string::npos || last == std::string::npos || last < first) return std::nullopt;
    auto payload = nlohmann::json::parse(output.begin() + first, output.begin() + last + 1, nullptr, false);
    if (!payload.is_object()) return std::nullopt;
    if (payload.contains("groups") && payload["groups"].is_array()) return payload;
    if (!payload.contains("status") || payload["status"] != "SUCCESS") return std::nullopt;
    const auto command = payload.find("command");
    if (command == payload.end() || !command->is_object()) return std::nullopt;
    const auto data = command->find("data");
    if (data == command->end() || !data->is_object() || !data->contains("groups") || !(*data)["groups"].is_array())
        return std::nullopt;
    return *data;
}

std::string agy_usage_error(const std::string& output) {
    if (output.find("not currently available in your location") != std::string::npos ||
        output.find("not available in your country") != std::string::npos ||
        output.find("not available in your region") != std::string::npos) return "region_unavailable";
    if (output.find("not eligible for antigravity") != std::string::npos) return "account_ineligible";
    if (output.find("no account quota") != std::string::npos) return "no_account_quota";
    if (output.find("not logged in") != std::string::npos ||
        output.find("please sign in") != std::string::npos ||
        output.find("authentication required") != std::string::npos) return "sign_in_required";
    return "unavailable";
}
}
std::string LimitsClient::resolve_executable() {
    if (const char* val = std::getenv("AIGIRL_CODEX_BIN"); val && *val) {
        return val;
    }
    std::vector<std::filesystem::path> candidates;
    const auto home_path = utf8_to_path(user_home_dir());
#ifdef _WIN32
    // Prefer native codex.exe binaries over .cmd shims to avoid spawning cmd.exe / node.exe wrappers.
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local) {
        candidates.emplace_back(utf8_to_path(local) / "Programs/codex/codex.exe");
        candidates.emplace_back(utf8_to_path(local) / "OpenAI/Codex/codex.exe");
        candidates.emplace_back(utf8_to_path(local) / "OpenAI/Codex/bin/codex.exe");
        candidates.emplace_back(utf8_to_path(local) / "Programs/OpenAI/Codex/codex.exe");
    }
    candidates.emplace_back(home_path / ".local/bin/codex.exe");
    candidates.emplace_back(home_path / ".cargo/bin/codex.exe");
    if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata) {
        const auto npm_root = utf8_to_path(appdata) / "npm/node_modules/@openai";
        candidates.emplace_back(npm_root / "codex-win32-x64/vendor/x86_64-pc-windows-msvc/codex/codex.exe");
        candidates.emplace_back(npm_root / "codex/vendor/x86_64-pc-windows-msvc/codex/codex.exe");
    }
    for (const auto& c : candidates) {
        if (is_real_codex_binary(c)) return path_utf8(c);
    }
    std::vector<std::string> path_dirs;
    if (const char* path_env = std::getenv("PATH"); path_env && *path_env) {
        std::string path_str(path_env);
        size_t pos = 0;
        while (pos <= path_str.size()) {
            size_t next = path_str.find(';', pos);
            path_dirs.push_back(path_str.substr(pos, next == std::string::npos ? std::string::npos : next - pos));
            if (next == std::string::npos) break;
            pos = next + 1;
        }
    }
    for (const auto& dir : path_dirs) {
        auto cand = utf8_to_path(dir.empty() ? "." : dir) / "codex.exe";
        if (is_real_codex_binary(cand)) return path_utf8(cand);
    }
    if (auto running = find_running_codex_exe(false); !running.empty()) {
        return running;
    }
    if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata) {
        auto cmd_cand = utf8_to_path(appdata) / "npm/codex.cmd";
        if (is_real_codex_binary(cmd_cand)) return path_utf8(cmd_cand);
    }
    for (const auto& dir : path_dirs) {
        auto cand = utf8_to_path(dir.empty() ? "." : dir) / "codex.cmd";
        if (is_real_codex_binary(cand)) return path_utf8(cand);
    }
    if (auto running_store = find_running_codex_exe(true); !running_store.empty()) {
        return running_store;
    }
    return "";
#else
    if (!home_path.empty()) {
        candidates.emplace_back(home_path / ".local/bin/codex");
#ifdef __APPLE__
        candidates.emplace_back(home_path / ".cargo/bin/codex");
        candidates.emplace_back(home_path / ".npm-global/bin/codex");
        candidates.emplace_back(home_path / ".volta/bin/codex");
#endif
    }
#ifdef __APPLE__
    candidates.emplace_back("/opt/homebrew/bin/codex");
    candidates.emplace_back("/usr/local/bin/codex");
    candidates.emplace_back("/Applications/Codex.app/Contents/Resources/codex");
    candidates.emplace_back("/Applications/ChatGPT.app/Contents/Resources/codex");
    if (!home_path.empty()) {
        candidates.emplace_back(home_path / "Applications/Codex.app/Contents/Resources/codex");
        candidates.emplace_back(home_path / "Applications/ChatGPT.app/Contents/Resources/codex");
    }
#else
    candidates.emplace_back("/usr/bin/codex");
    candidates.emplace_back("/usr/local/bin/codex");
#endif
    for (const auto& c : candidates) {
        if (is_real_codex_binary(c)) return c.string();
    }
    if (const char* path_env = std::getenv("PATH"); path_env && *path_env) {
        std::string path_str(path_env);
        size_t pos = 0;
        while (pos <= path_str.size()) {
            size_t next = path_str.find(':', pos);
            std::string dir = path_str.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
            auto cand = std::filesystem::path(dir.empty() ? "." : dir) / "codex";
            if (is_real_codex_binary(cand)) return cand.string();
            if (next == std::string::npos) break;
            pos = next + 1;
        }
    }
    return "";
#endif
}

LimitsClient::LimitsClient(std::string executable, double interval)
    : interval_(interval),
      auto_resolve_(executable.empty()) {
    executable_ = auto_resolve_ ? resolve_executable() : std::move(executable);
}

void LimitsClient::trigger_refresh() {
    next_request_ = 0.0;
    if (fd_ < 0 && child_ <= 0) {
        retry_at_ = 0.0;
    }
}
LimitsClient::~LimitsClient() {
    stop();
#ifndef _WIN32
    terminate_and_reap_blocking(child_);
#endif
}
void LimitsClient::reap(double now) {
#ifdef _WIN32
    (void)now;
    if (win_proc_) {
        if (WaitForSingleObject(static_cast<HANDLE>(win_proc_), 0) == WAIT_OBJECT_0) {
            CloseHandle(static_cast<HANDLE>(win_proc_));
            win_proc_ = nullptr;
            if (win_job_) {
                CloseHandle(static_cast<HANDLE>(win_job_));
                win_job_ = nullptr;
            }
            child_ = -1;
        }
    }
#else
    if (child_ <= 0) return;
    const pid_t res = waitpid(child_, nullptr, WNOHANG);
    if (res == child_ || (res < 0 && errno == ECHILD)) {
        child_ = -1;
        kill_at_ = 0.0;
        return;
    }
    if (res == 0 && kill_at_ > 0.0 && now >= kill_at_) {
        kill(child_, SIGKILL);
        kill_at_ = 0.0;
        const pid_t after = waitpid(child_, nullptr, WNOHANG);
        if (after == child_ || (after < 0 && errno == ECHILD)) child_ = -1;
    }
#endif
}
void LimitsClient::stop() {
#ifdef _WIN32
    if (win_in_write_) { CloseHandle(static_cast<HANDLE>(win_in_write_)); win_in_write_ = nullptr; }
    if (win_out_read_) { CloseHandle(static_cast<HANDLE>(win_out_read_)); win_out_read_ = nullptr; }
    fd_ = -1;
    if (win_job_) {
        CloseHandle(static_cast<HANDLE>(win_job_));
        win_job_ = nullptr;
    }
    if (win_proc_) {
        TerminateProcess(static_cast<HANDLE>(win_proc_), 1);
        WaitForSingleObject(static_cast<HANDLE>(win_proc_), 100);
        CloseHandle(static_cast<HANDLE>(win_proc_));
        win_proc_ = nullptr;
        child_ = -1;
    }
#else
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
    if (child_ > 0) {
        kill(child_, SIGTERM);
        const pid_t res = waitpid(child_, nullptr, WNOHANG);
        if (res == child_ || (res < 0 && errno == ECHILD)) {
            child_ = -1;
            kill_at_ = 0.0;
        } else {
            kill_at_ = clock_seconds() + 2.0;
        }
    }
#endif
    initialized_ = pending_ = false;
    input_.clear(); output_.clear();
    retry_at_ = clock_seconds() + 15;
}
void LimitsClient::queue(nlohmann::json message) { output_ += message.dump() + '\n'; }
bool LimitsClient::start() {
    reap(clock_seconds());
    if (auto_resolve_ && (executable_.empty() || !is_real_codex_binary(utf8_to_path(executable_)))) {
        executable_ = resolve_executable();
    }
    if (child_ > 0 || executable_.empty()) return false;
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE in_r = nullptr, in_w = nullptr, out_r = nullptr, out_w = nullptr;
    if (!CreatePipe(&in_r, &in_w, &sa, 0)) return false;
    if (!CreatePipe(&out_r, &out_w, &sa, 0)) { CloseHandle(in_r); CloseHandle(in_w); return false; }
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    HANDLE proc = nullptr;
    HANDLE job = nullptr;
    const bool ok = spawn_win_process(executable_, {"app-server", "--listen", "stdio://"},
                                      in_r, out_w, nul != INVALID_HANDLE_VALUE ? nul : out_w, proc, job, child_);
    CloseHandle(in_r);
    CloseHandle(out_w);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        CloseHandle(in_w);
        CloseHandle(out_r);
        child_ = -1;
        if (auto_resolve_) executable_.clear();
        return false;
    }
    win_proc_ = proc;
    win_job_ = job;
    win_in_write_ = in_w;
    win_out_read_ = out_r;
    fd_ = 1;
    deadline_ = clock_seconds() + 15;
    queue({{"id", 1}, {"method", "initialize"}, {"params", {
        {"clientInfo", {{"name", "aigirl"}, {"version", "0.1.0-OB"}}}}}});
    return true;
#else
    int pair[2];
    if (!create_unix_socketpair(pair)) return false;
    if (!move_above_stdio(pair[0]) || !move_above_stdio(pair[1])) {
        close(pair[0]);
        close(pair[1]);
        return false;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, pair[1], STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, pair[1], STDOUT_FILENO);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addclose(&actions, pair[0]);
    posix_spawn_file_actions_addclose(&actions, pair[1]);
    char arg1[] = "app-server", arg2[] = "--listen", arg3[] = "stdio://";
    char* args[] = {executable_.data(), arg1, arg2, arg3, nullptr};
    const int error = posix_spawnp(&child_, executable_.c_str(), &actions, nullptr, args, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pair[1]);
    if (error) {
        close(pair[0]);
        child_ = -1;
        if (auto_resolve_) executable_.clear();
        return false;
    }
    fd_ = pair[0];
    kill_at_ = 0.0;
    set_nonblocking(fd_);
    deadline_ = clock_seconds() + 15;
    queue({{"id", 1}, {"method", "initialize"}, {"params", {
        {"clientInfo", {{"name", "aigirl"}, {"version", "0.1.0-OB"}}}}}});
    return true;
#endif
}
std::optional<nlohmann::json> LimitsClient::poll() {
    const double now = clock_seconds();
    reap(now);
    if (fd_ < 0) {
        if (now < retry_at_) return std::nullopt;
        retry_at_ = now + 15;
        if (!start()) return std::nullopt;
    }
    if ((!initialized_ || pending_) && now >= deadline_) { stop(); return std::nullopt; }
    if (initialized_ && !pending_ && now >= next_request_) {
        queue({{"id", 2}, {"method", "account/rateLimits/read"}});
        pending_ = true;
        deadline_ = now + 15;
        next_request_ = now + interval_;
    }
    if (!output_.empty()) {
#ifdef _WIN32
        DWORD written = 0;
        if (win_in_write_ && WriteFile(static_cast<HANDLE>(win_in_write_), output_.data(),
                                       static_cast<DWORD>(output_.size()), &written, nullptr) && written > 0) {
            output_.erase(0, written);
        } else {
            stop(); return std::nullopt;
        }
#else
        const auto count = send(fd_, output_.data(), output_.size(), kMsgNoSignal | MSG_DONTWAIT);
        if (count > 0) output_.erase(0, count);
        else if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            stop(); return std::nullopt;
        }
#endif
    }
    std::optional<nlohmann::json> latest;
    char buffer[8192];
    for (int batch = 0; batch < 16; ++batch) {
#ifdef _WIN32
        if (!win_out_read_) { stop(); break; }
        DWORD avail = 0;
        if (!PeekNamedPipe(static_cast<HANDLE>(win_out_read_), nullptr, 0, nullptr, &avail, nullptr)) {
            stop(); break;
        }
        if (avail == 0) break;
        DWORD count = 0;
        if (!ReadFile(static_cast<HANDLE>(win_out_read_), buffer, std::min<DWORD>(avail, sizeof(buffer)), &count, nullptr) || count == 0) {
            stop(); break;
        }
#else
        const auto count = recv(fd_, buffer, sizeof(buffer), MSG_DONTWAIT);
        if (count == 0) { stop(); break; }
        if (count < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) stop();
            break;
        }
#endif
        input_.append(buffer, count);
        if (input_.size() > 1024 * 1024) { stop(); break; }
        size_t newline;
        while ((newline = input_.find('\n')) != std::string::npos) {
            auto message = nlohmann::json::parse(input_.substr(0, newline), nullptr, false);
            input_.erase(0, newline + 1);
            if (!message.is_object()) continue;
            if (message.value("id", nlohmann::json()) == 1) {
                if (!message.contains("result")) { stop(); return latest; }
                initialized_ = true;
                queue({{"method", "initialized"}});
                queue({{"id", 2}, {"method", "account/rateLimits/read"}});
                pending_ = true;
                deadline_ = now + 15;
                next_request_ = now + interval_;
            } else if (message.value("id", nlohmann::json()) == 2) {
                pending_ = false;
                if (message.contains("error")) {
                    stop();
                    return latest;
                }
                if (message.contains("result") && message["result"].is_object()) {
                    auto& result = message["result"];
                    auto by_id = result.value("rateLimitsByLimitId", nlohmann::json());
                    if (by_id.is_object() && by_id.contains("codex")) latest = by_id["codex"];
                    else if (result.contains("rateLimits")) latest = result["rateLimits"];
                }
            } else if (message.value("method", nlohmann::json()) == "account/rateLimits/updated") {
                auto params = message.value("params", nlohmann::json::object());
                if (params.is_object()) {
                    auto by_id = params.value("rateLimitsByLimitId", nlohmann::json());
                    if (by_id.is_object() && by_id.contains("codex")) latest = by_id["codex"];
                    else if (params.contains("rateLimits")) latest = params["rateLimits"];
                }
            }
        }
    }
    return latest;
}

std::string AntigravityLimitsClient::resolve_executable() {
    for (const char* env_var : {"AIGIRL_AGY_BIN", "AGY_CLI_BIN"}) {
        if (const char* val = std::getenv(env_var); val && *val) {
            return val;
        }
    }
    std::vector<std::filesystem::path> candidates;
    const auto home_path = utf8_to_path(user_home_dir());
#ifdef _WIN32
    // Prefer native agy.exe binaries (starting with the official install.ps1 path) over .cmd wrappers.
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local) {
        candidates.emplace_back(utf8_to_path(local) / "agy/bin/agy.exe");
        candidates.emplace_back(utf8_to_path(local) / "Programs/Antigravity/bin/agy.exe");
    }
    candidates.emplace_back(home_path / ".local/bin/agy.exe");
    candidates.emplace_back(home_path / ".gemini/antigravity-cli/bin/agy.exe");
    candidates.emplace_back(home_path / ".gemini/antigravity/bin/agy.exe");
    for (const auto& c : candidates) {
        if (is_real_agy_binary(c)) return path_utf8(c);
    }
    std::vector<std::string> path_dirs;
    if (const char* path_env = std::getenv("PATH"); path_env && *path_env) {
        std::string path_str(path_env);
        size_t pos = 0;
        while (pos <= path_str.size()) {
            size_t next = path_str.find(';', pos);
            path_dirs.push_back(path_str.substr(pos, next == std::string::npos ? std::string::npos : next - pos));
            if (next == std::string::npos) break;
            pos = next + 1;
        }
    }
    for (const auto& dir : path_dirs) {
        auto cand = utf8_to_path(dir.empty() ? "." : dir) / "agy.exe";
        if (is_real_agy_binary(cand)) return path_utf8(cand);
    }
    if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata) {
        auto npm_cmd = utf8_to_path(appdata) / "npm/agy.cmd";
        if (is_real_agy_binary(npm_cmd)) return path_utf8(npm_cmd);
    }
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local) {
        auto prog_cmd = utf8_to_path(local) / "Programs/Antigravity/bin/agy.cmd";
        if (is_real_agy_binary(prog_cmd)) return path_utf8(prog_cmd);
    }
    for (const auto& dir : path_dirs) {
        auto cand = utf8_to_path(dir.empty() ? "." : dir) / "agy.cmd";
        if (is_real_agy_binary(cand)) return path_utf8(cand);
    }
    return "";
#else
#ifdef __APPLE__
    candidates.emplace_back("/opt/homebrew/bin/agy");
    candidates.emplace_back("/usr/local/bin/agy");
    candidates.emplace_back("/Applications/Antigravity.app/Contents/Resources/app/bin/agy");
    if (!home_path.empty()) {
        candidates.emplace_back(home_path / ".local/bin/agy");
        candidates.emplace_back(home_path / ".gemini/antigravity/bin/agy");
        candidates.emplace_back(home_path / ".gemini/antigravity-cli/bin/agy");
        candidates.emplace_back(home_path / "Applications/Antigravity.app/Contents/Resources/app/bin/agy");
    }
#else
    candidates.emplace_back("/usr/bin/agy");
    candidates.emplace_back("/usr/local/bin/agy");
    if (const char* home = std::getenv("HOME"); home && *home) {
        candidates.emplace_back(std::filesystem::path(home) / ".gemini/antigravity/bin/agy");
        candidates.emplace_back(std::filesystem::path(home) / ".gemini/antigravity-cli/bin/agy");
    }
#endif
    for (const auto& c : candidates) {
        if (is_real_agy_binary(c)) return c.string();
    }
    if (const char* path_env = std::getenv("PATH"); path_env && *path_env) {
        std::string path_str(path_env);
        size_t pos = 0;
        while (pos <= path_str.size()) {
            size_t next = path_str.find(':', pos);
            std::string dir = path_str.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
            auto cand = std::filesystem::path(dir.empty() ? "." : dir) / "agy";
            if (is_real_agy_binary(cand)) return cand.string();
            if (next == std::string::npos) break;
            pos = next + 1;
        }
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        auto real_fallback = std::filesystem::path(home) / ".local/bin/agy-real";
        if (is_real_agy_binary(real_fallback)) return real_fallback.string();
    }
    return "";
#endif
}

AntigravityLimitsClient::AntigravityLimitsClient(std::string executable, double interval)
    : interval_(interval),
      auto_resolve_(executable.empty()) {
    executable_ = auto_resolve_ ? resolve_executable() : std::move(executable);
}

AntigravityLimitsClient::~AntigravityLimitsClient() {
    stop();
#ifndef _WIN32
    terminate_and_reap_blocking(child_);
#endif
}

void AntigravityLimitsClient::reap(double now) {
#ifdef _WIN32
    (void)now;
    if (win_proc_) {
        if (WaitForSingleObject(static_cast<HANDLE>(win_proc_), 0) == WAIT_OBJECT_0) {
            CloseHandle(static_cast<HANDLE>(win_proc_));
            win_proc_ = nullptr;
            if (win_job_) {
                CloseHandle(static_cast<HANDLE>(win_job_));
                win_job_ = nullptr;
            }
            child_ = -1;
        }
    }
#else
    if (child_ <= 0) return;
    const pid_t res = waitpid(child_, nullptr, WNOHANG);
    if (res == child_ || (res < 0 && errno == ECHILD)) {
        child_ = -1;
        kill_at_ = 0.0;
        term_sent_ = false;
        return;
    }
    if (res == 0 && fd_ < 0 && err_fd_ < 0) {
        if (kill_at_ <= 0.0) {
            kill_at_ = now + 2.0;
        } else if (now >= kill_at_) {
            if (!term_sent_) {
                kill(child_, SIGTERM);
                term_sent_ = true;
                kill_at_ = now + 2.0;
            } else {
                kill(child_, SIGKILL);
                kill_at_ = 0.0;
            }
            const pid_t after = waitpid(child_, nullptr, WNOHANG);
            if (after == child_ || (after < 0 && errno == ECHILD)) {
                child_ = -1;
                kill_at_ = 0.0;
                term_sent_ = false;
            }
        }
    }
#endif
}

void AntigravityLimitsClient::stop() {
#ifdef _WIN32
    if (win_out_read_) { CloseHandle(static_cast<HANDLE>(win_out_read_)); win_out_read_ = nullptr; }
    if (win_err_read_) { CloseHandle(static_cast<HANDLE>(win_err_read_)); win_err_read_ = nullptr; }
    fd_ = -1;
    err_fd_ = -1;
    if (win_job_) {
        CloseHandle(static_cast<HANDLE>(win_job_));
        win_job_ = nullptr;
    }
    if (win_proc_) {
        TerminateProcess(static_cast<HANDLE>(win_proc_), 1);
        WaitForSingleObject(static_cast<HANDLE>(win_proc_), 100);
        CloseHandle(static_cast<HANDLE>(win_proc_));
        win_proc_ = nullptr;
        child_ = -1;
    }
#else
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
    if (err_fd_ >= 0) close(err_fd_);
    err_fd_ = -1;
    if (child_ > 0) {
        kill(child_, SIGTERM);
        term_sent_ = true;
        const pid_t res = waitpid(child_, nullptr, WNOHANG);
        if (res == child_ || (res < 0 && errno == ECHILD)) {
            child_ = -1;
            kill_at_ = 0.0;
            term_sent_ = false;
        } else {
            kill_at_ = clock_seconds() + 2.0;
        }
    }
#endif
    buffer_.clear();
    err_buffer_.clear();
}

void AntigravityLimitsClient::trigger_refresh() {
    const double now = clock_seconds();
    const double earliest = std::max(now + 1.0, started_at_ > 0.0 ? started_at_ + 5.0 : now);
    if (next_request_ <= 0.0 || next_request_ > earliest) {
        next_request_ = earliest;
    }
}

AntigravityLimitsClient::StartResult AntigravityLimitsClient::start() {
    if (auto_resolve_ && (executable_.empty() || !is_real_agy_binary(utf8_to_path(executable_)))) {
        executable_ = resolve_executable();
    }
    if (executable_.empty()) return StartResult::Missing;
    if (executable_.find('/') != std::string::npos || executable_.find('\\') != std::string::npos) {
        if (!is_file_executable(utf8_to_path(executable_))) {
            return StartResult::Missing;
        }
    }
    reap(clock_seconds());
    if (child_ > 0) return StartResult::Failed;
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE out_r = nullptr, out_w = nullptr, err_r = nullptr, err_w = nullptr;
    if (!CreatePipe(&out_r, &out_w, &sa, 0)) return StartResult::Failed;
    if (!CreatePipe(&err_r, &err_w, &sa, 0)) { CloseHandle(out_r); CloseHandle(out_w); return StartResult::Failed; }
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ, &sa, OPEN_EXISTING, 0, nullptr);
    const std::vector<std::string> args = legacy_usage_
        ? std::vector<std::string>{"--log-file", "NUL", "-p", "/usage", "--output-format", "json"}
        : std::vector<std::string>{"usage", "--output-format", "json"};
    HANDLE proc = nullptr;
    HANDLE job = nullptr;
    const bool ok = spawn_win_process(executable_, args,
                                      nul_in != INVALID_HANDLE_VALUE ? nul_in : nullptr,
                                      out_w, err_w, proc, job, child_);
    CloseHandle(out_w);
    CloseHandle(err_w);
    if (nul_in != INVALID_HANDLE_VALUE) CloseHandle(nul_in);
    if (!ok) {
        CloseHandle(out_r);
        CloseHandle(err_r);
        child_ = -1;
        return GetLastError() == ERROR_FILE_NOT_FOUND ? StartResult::Missing : StartResult::Failed;
    }
    win_proc_ = proc;
    win_job_ = job;
    win_out_read_ = out_r;
    win_err_read_ = err_r;
    fd_ = 1;
    err_fd_ = 1;
    buffer_.clear();
    err_buffer_.clear();
    started_at_ = clock_seconds();
    deadline_ = started_at_ + 20.0;
    next_request_ = started_at_ + interval_;
    return StartResult::Started;
#else
    int out_pipe[2];
    if (!create_pipe_cloexec(out_pipe, false)) return StartResult::Failed;
    int err_pipe[2];
    if (!create_pipe_cloexec(err_pipe, false)) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        return StartResult::Failed;
    }
    if (!move_above_stdio(out_pipe[0]) || !move_above_stdio(out_pipe[1]) ||
        !move_above_stdio(err_pipe[0]) || !move_above_stdio(err_pipe[1])) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        close(err_pipe[0]);
        close(err_pipe[1]);
        return StartResult::Failed;
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, out_pipe[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, err_pipe[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, out_pipe[0]);
    posix_spawn_file_actions_addclose(&actions, out_pipe[1]);
    posix_spawn_file_actions_addclose(&actions, err_pipe[0]);
    posix_spawn_file_actions_addclose(&actions, err_pipe[1]);

    char log_file[] = "--log-file", null_file[] = "/dev/null", print[] = "-p", slash_usage[] = "/usage",
         usage[] = "usage", format[] = "--output-format", json[] = "json";
    char* current[] = {executable_.data(), usage, format, json, nullptr};
    char* legacy[] = {executable_.data(), log_file, null_file, print, slash_usage, format, json, nullptr};
    const int error = posix_spawnp(&child_, executable_.c_str(), &actions, nullptr,
                                  legacy_usage_ ? legacy : current, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(out_pipe[1]);
    close(err_pipe[1]);
    if (error != 0) {
        close(out_pipe[0]);
        close(err_pipe[0]);
        child_ = -1;
        return error == ENOENT ? StartResult::Missing : StartResult::Failed;
    }
    fd_ = out_pipe[0];
    err_fd_ = err_pipe[0];
    kill_at_ = 0.0;
    term_sent_ = false;
    set_nonblocking(fd_);
    set_nonblocking(err_fd_);
    buffer_.clear();
    err_buffer_.clear();
    started_at_ = clock_seconds();
    deadline_ = started_at_ + 20.0;
    next_request_ = started_at_ + interval_;
    return StartResult::Started;
#endif
}

std::optional<nlohmann::json> AntigravityLimitsClient::poll() {
    const double now = clock_seconds();
    reap(now);
    if (fd_ < 0 && err_fd_ < 0) {
        if (child_ > 0 || now < retry_at_ || now < next_request_) return std::nullopt;
        const auto res = start();
        if (res != StartResult::Started) {
            retry_at_ = now + 30.0;
            return nlohmann::json{{"usage_status", res == StartResult::Missing ? "cli_missing" : "unavailable"}};
        }
    }

#ifdef _WIN32
    auto drain_win = [&](void*& handle_ptr, int& active_flag, std::string& target) -> bool {
        if (active_flag < 0 || !handle_ptr) { active_flag = -1; return true; }
        char chunk[8192];
        for (int batch = 0; batch < 16; ++batch) {
            DWORD avail = 0;
            if (!PeekNamedPipe(static_cast<HANDLE>(handle_ptr), nullptr, 0, nullptr, &avail, nullptr)) {
                CloseHandle(static_cast<HANDLE>(handle_ptr));
                handle_ptr = nullptr;
                active_flag = -1;
                return true;
            }
            if (avail == 0) return true;
            DWORD count = 0;
            if (!ReadFile(static_cast<HANDLE>(handle_ptr), chunk, std::min<DWORD>(avail, sizeof(chunk)), &count, nullptr) || count == 0) {
                CloseHandle(static_cast<HANDLE>(handle_ptr));
                handle_ptr = nullptr;
                active_flag = -1;
                return true;
            }
            target.append(chunk, count);
            if (target.size() > 1024 * 1024) return false;
        }
        return true;
    };
    const bool drain_ok = drain_win(win_out_read_, fd_, buffer_) && drain_win(win_err_read_, err_fd_, err_buffer_);
#else
    auto drain_fd = [&](int& pipe_fd, std::string& target) -> bool {
        if (pipe_fd < 0) return true;
        char chunk[8192];
        for (int batch = 0; batch < 16; ++batch) {
            const ssize_t count = read(pipe_fd, chunk, sizeof(chunk));
            if (count == 0) {
                close(pipe_fd);
                pipe_fd = -1;
                return true;
            }
            if (count < 0) {
                if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                    return false;
                }
                return true;
            }
            target.append(chunk, static_cast<size_t>(count));
            if (target.size() > 1024 * 1024) {
                return false;
            }
        }
        return true;
    };
    const bool drain_ok = drain_fd(fd_, buffer_) && drain_fd(err_fd_, err_buffer_);
#endif

    if (!drain_ok) {
        stop();
        if (legacy_usage_ && tried_legacy_fallback_) {
            legacy_usage_ = false;
            tried_legacy_fallback_ = false;
        }
        retry_at_ = now + 30.0;
        return nlohmann::json{{"usage_status", "unavailable"}};
    }

    if (fd_ < 0 && err_fd_ < 0) {
        reap(now);
        next_request_ = now + interval_;

        auto parsed_data = parse_agy_usage(buffer_);
        if (!parsed_data && !err_buffer_.empty()) {
            parsed_data = parse_agy_usage(err_buffer_);
        }
        if (parsed_data) {
            if (!legacy_usage_) current_usage_ok_ = true;
            tried_legacy_fallback_ = false;
            buffer_.clear();
            err_buffer_.clear();
            (*parsed_data)["usage_status"] = "available";
            return parsed_data;
        }
        std::string combined = buffer_;
        if (!err_buffer_.empty()) {
            if (!combined.empty()) combined.push_back('\n');
            combined += err_buffer_;
        }
        std::transform(combined.begin(), combined.end(), combined.begin(),
                       [](unsigned char ch) { return std::tolower(ch); });
        const bool unknown_usage = combined.find("usage") != std::string::npos &&
            (combined.find("unknown command") != std::string::npos ||
             combined.find("unknown subcommand") != std::string::npos ||
             combined.find("unrecognized command") != std::string::npos);
        const auto status = agy_usage_error(combined);
        buffer_.clear();
        err_buffer_.clear();
        if (!legacy_usage_ && (unknown_usage || (status == "unavailable" && !current_usage_ok_ && !tried_legacy_fallback_))) {
            legacy_usage_ = true;
            tried_legacy_fallback_ = true;
            next_request_ = now;
            return std::nullopt;
        }
        if (legacy_usage_ && status == "unavailable" && tried_legacy_fallback_) {
            legacy_usage_ = false;
            tried_legacy_fallback_ = false;
        }
        retry_at_ = now + (status == "unavailable" ? 30.0 : 300.0);
        return nlohmann::json{{"usage_status", status}};
    }

    if ((fd_ >= 0 || err_fd_ >= 0) && now >= deadline_) {
        stop();
        if (!legacy_usage_ && !current_usage_ok_ && !tried_legacy_fallback_) {
            legacy_usage_ = true;
            tried_legacy_fallback_ = true;
            next_request_ = now;
            return std::nullopt;
        }
        if (legacy_usage_ && tried_legacy_fallback_) {
            legacy_usage_ = false;
            tried_legacy_fallback_ = false;
        }
        retry_at_ = now + 30.0;
        return nlohmann::json{{"usage_status", "unavailable"}};
    }
    return std::nullopt;
}
} // namespace aigirl
