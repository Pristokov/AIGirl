// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "process.hpp"
#include "platform.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#ifdef _WIN32
#include <shellapi.h>
#include <tlhelp32.h>
#include <winternl.h>
#elif defined(__APPLE__)
#include <cstring>
#include <libproc.h>
#include <sys/proc_info.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <unistd.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace aigirl {
namespace {

namespace fs = std::filesystem;

std::string lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

struct ProcEntry {
    pid_t pid{0};
    pid_t ppid{0};
    std::string exe_name;
    std::string exe_path;
    std::string comm;
    std::vector<std::string> args;
    bool zombie{false};
};

#ifdef _WIN32
struct WinPebInfo {
    std::vector<std::string> args;
    std::string cwd;
};

using NtQueryInfoProcFn = LONG(NTAPI*)(HANDLE, PROCESSINFOCLASS, PVOID, ULONG, PULONG);

bool read_win32_peb(HANDLE hproc, WinPebInfo& out) {
    static const auto nt_query = []() -> NtQueryInfoProcFn {
        if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
            return reinterpret_cast<NtQueryInfoProcFn>(GetProcAddress(ntdll, "NtQueryInformationProcess"));
        }
        return nullptr;
    }();
    if (!nt_query) return false;
    PROCESS_BASIC_INFORMATION pbi{};
    ULONG ret_len = 0;
    if (nt_query(hproc, ProcessBasicInformation, &pbi, sizeof(pbi), &ret_len) != 0 || !pbi.PebBaseAddress) {
        return false;
    }
    // Offset of ProcessParameters in 64-bit PEB is 0x20.
    PVOID params_ptr = nullptr;
    SIZE_T read_bytes = 0;
    const auto peb_addr = reinterpret_cast<uintptr_t>(pbi.PebBaseAddress);
    if (!ReadProcessMemory(hproc, reinterpret_cast<LPCVOID>(peb_addr + 0x20), &params_ptr, sizeof(params_ptr), &read_bytes) ||
        !params_ptr) {
        return false;
    }
    // In 64-bit RTL_USER_PROCESS_PARAMETERS:
    // CurrentDirectory.DosPath (UNICODE_STRING) is at offset 0x38
    // CommandLine (UNICODE_STRING) is at offset 0x70
    auto read_ustr = [&](uintptr_t offset, std::wstring& dst) -> bool {
        UNICODE_STRING ustr{};
        if (!ReadProcessMemory(hproc, reinterpret_cast<LPCVOID>(reinterpret_cast<uintptr_t>(params_ptr) + offset),
                               &ustr, sizeof(ustr), &read_bytes) || ustr.Length == 0 || ustr.Length > 32768 || !ustr.Buffer) {
            return false;
        }
        dst.resize(ustr.Length / sizeof(wchar_t));
        return ReadProcessMemory(hproc, ustr.Buffer, dst.data(), ustr.Length, &read_bytes) != 0;
    };

    std::wstring cmdline_w;
    if (read_ustr(0x70, cmdline_w)) {
        int argc = 0;
        if (LPWSTR* argv = CommandLineToArgvW(cmdline_w.c_str(), &argc)) {
            for (int i = 0; i < argc; ++i) {
                out.args.push_back(wide_to_utf8(argv[i]));
            }
            LocalFree(argv);
        }
    }
    std::wstring cwd_w;
    if (read_ustr(0x38, cwd_w)) {
        std::string cwd = wide_to_utf8(cwd_w);
        while (cwd.size() > 3 && (cwd.back() == '\\' || cwd.back() == '/')) cwd.pop_back();
        out.cwd = std::move(cwd);
    }
    return true;
}

std::string strip_exe_ext(std::string name) {
    const auto low = lower_ascii(name);
    if (low.size() > 4 && low.ends_with(".exe")) {
        name.resize(name.size() - 4);
    }
    return name;
}
#else
#ifdef __APPLE__
bool read_macos_proc_args(pid_t pid, std::vector<std::string>& out_args) {
    int mib[3] = {CTL_KERN, KERN_PROCARGS2, pid};
    size_t size = 0;
    if (sysctl(mib, 3, nullptr, &size, nullptr, 0) != 0 || size < sizeof(int) + 1) {
        return false;
    }
    if (size > 256 * 1024) size = 256 * 1024;
    std::vector<char> buf(size, '\0');
    if (sysctl(mib, 3, buf.data(), &size, nullptr, 0) != 0 || size < sizeof(int) + 1) {
        return false;
    }
    int argc = 0;
    std::memcpy(&argc, buf.data(), sizeof(argc));
    if (argc <= 0 || argc > 1024) return false;

    size_t pos = sizeof(int);
    while (pos < size && buf[pos] != '\0') ++pos;
    while (pos < size && buf[pos] == '\0') ++pos;

    for (int i = 0; i < argc && pos < size; ++i) {
        const size_t start = pos;
        while (pos < size && buf[pos] != '\0') ++pos;
        out_args.emplace_back(buf.data() + start, pos - start);
        if (pos < size && buf[pos] == '\0') ++pos;
    }
    return !out_args.empty();
}

std::vector<ProcEntry> scan_macos_native_procs() {
    std::vector<ProcEntry> entries;
    const uid_t my_uid = getuid();
    int bytes = proc_listpids(PROC_ALL_PIDS, 0, nullptr, 0);
    if (bytes <= 0) return entries;
    std::vector<pid_t> pids(static_cast<size_t>(bytes) / sizeof(pid_t) + 64, 0);
    bytes = proc_listpids(PROC_ALL_PIDS, 0, pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
    if (bytes <= 0) return entries;
    const size_t count = static_cast<size_t>(bytes) / sizeof(pid_t);
    entries.reserve(count);

    for (size_t i = 0; i < count; ++i) {
        const pid_t pid = pids[i];
        if (pid <= 0) continue;

        struct proc_bsdinfo bsd{};
        if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &bsd, sizeof(bsd)) != static_cast<int>(sizeof(bsd))) {
            continue;
        }
        if (bsd.pbi_uid != my_uid) continue;
        if (bsd.pbi_status == SZOMB) continue;

        ProcEntry entry;
        entry.pid = pid;
        entry.ppid = static_cast<pid_t>(bsd.pbi_ppid);
        entry.comm = std::string(bsd.pbi_name[0] ? bsd.pbi_name : bsd.pbi_comm);

        char pathbuf[PROC_PIDPATHINFO_MAXSIZE]{};
        if (proc_pidpath(pid, pathbuf, sizeof(pathbuf)) > 0) {
            entry.exe_path = pathbuf;
            entry.exe_name = fs::path(pathbuf).filename().string();
        } else {
            entry.exe_name = entry.comm;
        }

        const auto low = lower_ascii(entry.exe_name);
        const auto low_path = lower_ascii(entry.exe_path);
        const bool interesting =
            (low == "antigravity" || low == "antigravity-app" || low == "antigravity-cli" ||
             low == "antigravity_cli" || low == "agy" || low == "agy-real" || low == "agy.real" ||
             low == "agy-cli" || low == "agy_cli" || low == "codex" || low == "codex-desktop" ||
             low == "claude" || low == "claude-code" || low == "claude_code" ||
             low == "deepseek harness" || low == "deepseek-harness" || low == "dsh" ||
             low == "chatgpt" || low == "electron" || low == "code" || low == "cursor" ||
             low == "windsurf" || low == "node" || low == "nodejs" || low == "bun" || low == "deno" ||
             low == "zsh" || low == "bash" || low == "fish" || low == "sh" || low == "pwsh" ||
             low == "terminal" || low == "iterm2" || low == "warp" || low == "ghostty" ||
             low == "kitty" || low == "alacritty" || low == "wezterm-gui" || low == "wezterm" ||
             low.starts_with("language_server") ||
             low_path.find("antigravity.app") != std::string::npos ||
             low_path.find("chatgpt.app") != std::string::npos ||
             low_path.find("codex.app") != std::string::npos ||
             low_path.find("/claude/versions/") != std::string::npos);
        if (interesting) {
            read_macos_proc_args(pid, entry.args);
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}
#endif

bool read_proc_entry(const fs::path& dir, uid_t uid, ProcEntry& out) {
    const auto name = dir.filename().string();
    if (name.empty() || !std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isdigit(c); })) {
        return false;
    }
    struct stat owner{};
    if (stat(dir.c_str(), &owner) != 0 || owner.st_uid != uid) {
        return false;
    }
    try {
        out.pid = static_cast<pid_t>(std::stoi(name));
    } catch (...) {
        return false;
    }

    std::ifstream status(dir / "status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.starts_with("State:") && line.find('Z') != std::string::npos) {
            out.zombie = true;
        } else if (line.starts_with("PPid:")) {
            try {
                out.ppid = static_cast<pid_t>(std::stoi(line.substr(5)));
            } catch (...) {}
        }
    }
    if (out.zombie) return false;

    std::error_code link_ec;
    auto exe = fs::read_symlink(dir / "exe", link_ec);
    if (!link_ec) {
        out.exe_path = exe.string();
        out.exe_name = exe.filename().string();
    }

    std::ifstream comm_f(dir / "comm");
    if (comm_f) {
        std::getline(comm_f, out.comm);
    }

    std::ifstream cmdline(dir / "cmdline", std::ios::binary);
    std::string arg;
    while (std::getline(cmdline, arg, '\0')) {
        out.args.push_back(arg);
    }
    return true;
}
#endif

std::string normalize_slashes_lower(std::string s) {
    std::replace(s.begin(), s.end(), '\\', '/');
    return lower_ascii(std::move(s));
}

std::string basename_lower(const std::string& p) {
    const auto norm = normalize_slashes_lower(p);
    const auto pos = norm.rfind('/');
    return pos == std::string::npos ? norm : norm.substr(pos + 1);
}

std::string strip_exe_suffix(std::string name) {
    if (name.size() > 4 && name.ends_with(".exe")) {
        name.resize(name.size() - 4);
    }
    return name;
}

bool is_shell_name(const std::string& raw_name) {
    const auto base = strip_exe_suffix(basename_lower(raw_name));
    return base == "bash" || base == "sh" || base == "zsh" || base == "fish" ||
           base == "cmd" || base == "powershell" || base == "pwsh";
}

bool is_powershell_name(const std::string& raw_name) {
    const auto base = strip_exe_suffix(basename_lower(raw_name));
    return base == "powershell" || base == "pwsh" || base == "powershell_ise";
}

bool is_cmd_name(const std::string& raw_name) {
    const auto base = strip_exe_suffix(basename_lower(raw_name));
    return base == "cmd";
}

bool is_console_host_name(const std::string& raw_name) {
    const auto base = strip_exe_suffix(basename_lower(raw_name));
    return base == "conhost" || base == "openconsole";
}

bool is_terminal_host_name(const std::string& raw_name) {
    const auto base = strip_exe_suffix(basename_lower(raw_name));
    return base == "windowsterminal" || base == "wt" || base == "conhost" || base == "openconsole" ||
           base == "mintty" || base == "kitty" || base == "alacritty" || base == "foot" ||
           base == "wezterm" || base == "wezterm-gui" || base == "ghostty" || base == "konsole" ||
           base == "gnome-terminal" || base == "gnome-terminal-server" || base == "xterm" ||
           base == "terminal" || base == "iterm2" || base == "warp" || base == "hyper" ||
           base == "tabby" || base == "rio";
}

bool is_ide_host_name(const std::string& raw_name) {
    const auto base = strip_exe_suffix(basename_lower(raw_name));
    return base == "antigravity" || base == "antigravity-app" || base == "code" ||
           base == "code-oss" || base == "vscodium" || base == "cursor" || base == "windsurf";
}

bool is_js_runtime_name(const std::string& raw_name) {
    const auto base = strip_exe_suffix(basename_lower(raw_name));
    return base == "node" || base == "nodejs" || base == "bun" || base == "deno";
}

bool is_shell_or_interpreter(const std::string& exe_path) {
    const auto base = strip_exe_suffix(basename_lower(exe_path));
    return is_shell_name(base) || base.starts_with("python");
}

std::string extract_first_command_token(const std::string& command_line) {
    size_t i = 0;
    const size_t n = command_line.size();
    auto skip_ws = [&]() {
        while (i < n && std::isspace(static_cast<unsigned char>(command_line[i]))) ++i;
    };
    skip_ws();
    // Skip PowerShell call operator `&` or dot-sourcing `.`
    while (i < n && (command_line[i] == '&' || command_line[i] == '.')) {
        if (i + 1 < n && std::isspace(static_cast<unsigned char>(command_line[i + 1]))) {
            ++i;
            skip_ws();
            continue;
        }
        break;
    }
    if (i >= n) return "";
    std::string token;
    if (command_line[i] == '"' || command_line[i] == '\'') {
        const char q = command_line[i++];
        while (i < n && command_line[i] != q) token.push_back(command_line[i++]);
    } else {
        while (i < n && !std::isspace(static_cast<unsigned char>(command_line[i])) &&
               command_line[i] != ';' && command_line[i] != '|' && command_line[i] != '&') {
            token.push_back(command_line[i++]);
        }
    }
    return token;
}

bool command_has_non_interactive_agy_flag(const std::string& lowered_text) {
    return lowered_text.find("--output-format") != std::string::npos ||
           lowered_text.find("/usage") != std::string::npos ||
           lowered_text.find(" usage") != std::string::npos ||
           lowered_text.find("--version") != std::string::npos ||
           lowered_text.find("--help") != std::string::npos ||
           lowered_text.find("install.ps1") != std::string::npos ||
           lowered_text.find("install.cmd") != std::string::npos;
}

bool is_agy_usage_probe(const std::vector<std::string>& args) {
    bool has_usage = false;
    bool has_output_format = false;
    bool has_print_flag = false;
    bool has_slash_usage = false;
    for (size_t i = 1; i < args.size(); ++i) {
        const auto a = lower_ascii(args[i]);
        if (a == "usage") has_usage = true;
        if (a == "--output-format" || a.starts_with("--output-format=")) has_output_format = true;
        if (a == "-p" || a == "--print") has_print_flag = true;
        if (a == "/usage") has_slash_usage = true;
        if (a.find("/usage") != std::string::npos && a.find("--output-format") != std::string::npos) return true;
        if (a.find(" usage ") != std::string::npos && a.find("--output-format") != std::string::npos) return true;
    }
    if (has_usage && (has_output_format || args.size() == 2)) return true;
    if (has_print_flag && has_slash_usage) return true;
    return false;
}

bool is_agy_script_or_bin_token(const std::string& raw_token) {
    if (raw_token.empty()) return false;
    const auto norm = normalize_slashes_lower(raw_token);
    const auto base = basename_lower(norm);
    if (base.find("wrapper") != std::string::npos || base.find("install") != std::string::npos) return false;
    if (base == "agy" || base == "agy.exe" || base == "agy.cmd" || base == "agy.bat" || base == "agy.ps1" ||
        base == "agy-real" || base == "agy-real.exe" || base == "agy.real" ||
        base == "agy-cli" || base == "agy-cli.exe" || base == "agy-cli.cmd" || base == "agy-cli.ps1" ||
        base == "agy_cli" || base == "agy_cli.exe" ||
        base == "antigravity-cli" || base == "antigravity-cli.exe" ||
        base == "antigravity-cli.cmd" || base == "antigravity-cli.ps1" ||
        base == "antigravity_cli" || base == "antigravity_cli.exe") {
        return true;
    }
    return false;
}

bool is_agy_node_script(const std::string& raw_token) {
    if (raw_token.empty() || raw_token[0] == '-') return false;
    const auto norm = normalize_slashes_lower(raw_token);
    const auto base = basename_lower(norm);
    if (base.find("wrapper") != std::string::npos || base.find("install") != std::string::npos) return false;
    if (base == "agy" || base == "agy.js" || base == "agy.mjs" || base == "agy.cjs" ||
        base == "agy-cli.js" || base == "agy-cli.mjs" || base == "agy-cli.cjs" ||
        base == "antigravity-cli" || base == "antigravity-cli.js" ||
        base == "antigravity-cli.mjs" || base == "antigravity-cli.cjs") {
        return true;
    }
    if (norm.find("/antigravity-cli/") != std::string::npos ||
        norm.find("/@google/antigravity") != std::string::npos ||
        norm.find("/agy-cli/") != std::string::npos ||
        norm.find("/agy/bin/") != std::string::npos ||
        norm.find("/agy/dist/") != std::string::npos) {
        return true;
    }
    return false;
}

bool is_codex_script_or_bin_token(const std::string& raw_token) {
    if (raw_token.empty()) return false;
    const auto base = basename_lower(raw_token);
    if (base.find("wrapper") != std::string::npos) return false;
    return base == "codex" || base == "codex.exe" || base == "codex.cmd" ||
           base == "codex.bat" || base == "codex.ps1";
}

bool is_codex_node_script(const std::string& raw_token) {
    if (raw_token.empty() || raw_token[0] == '-') return false;
    const auto norm = normalize_slashes_lower(raw_token);
    const auto base = basename_lower(norm);
    if (base.find("wrapper") != std::string::npos) return false;
    if (base == "codex" || base == "codex.js" || base == "codex.mjs" || base == "codex.cjs") return true;
    return norm.find("/@openai/codex/") != std::string::npos || norm.find("/codex/bin/") != std::string::npos;
}

bool is_claude_versioned_native_path(const std::string& exe_path) {
    if (exe_path.empty()) return false;
    const auto norm = normalize_slashes_lower(exe_path);
    const auto marker = norm.find("/claude/versions/");
    if (marker == std::string::npos) return false;
    const auto rest = norm.substr(marker + 17);
    if (rest.empty() || rest.find('/') != std::string::npos) return false;
    auto version = rest;
    if (version.size() > 4 && version.ends_with(".exe")) version.resize(version.size() - 4);
    return !version.empty() &&
           std::all_of(version.begin(), version.end(), [](unsigned char c) { return std::isdigit(c) || c == '.'; });
}

bool command_has_non_interactive_claude_flag(const std::string& lowered_text) {
    return lowered_text.find("--version") != std::string::npos ||
           lowered_text.find("--help") != std::string::npos ||
           lowered_text.find("install.ps1") != std::string::npos ||
           lowered_text.find("install.cmd") != std::string::npos ||
           lowered_text.find("mcp serve") != std::string::npos ||
           lowered_text.find("--chrome-native-host") != std::string::npos ||
           lowered_text.find("--claude-in-chrome-mcp") != std::string::npos;
}

bool is_claude_probe(const std::vector<std::string>& args) {
    bool saw_mcp = false;
    for (size_t i = 1; i < args.size(); ++i) {
        const auto a = lower_ascii(args[i]);
        if (a == "--version" || a == "--help" ||
            a == "--chrome-native-host" || a == "--claude-in-chrome-mcp" ||
            a.starts_with("--type=")) {
            return true;
        }
        if ((a == "-v" || a == "-h") && args.size() == 2) return true;
        if (a == "mcp") saw_mcp = true;
        else if (saw_mcp && a == "serve") return true;
    }
    return false;
}

bool is_claude_script_or_bin_token(const std::string& raw_token) {
    if (raw_token.empty()) return false;
    const auto base = basename_lower(raw_token);
    if (base.find("wrapper") != std::string::npos || base.find("install") != std::string::npos) return false;
    return base == "claude" || base == "claude.exe" || base == "claude.cmd" ||
           base == "claude.bat" || base == "claude.ps1" ||
           base == "claude-code" || base == "claude-code.exe" ||
           base == "claude-code.cmd" || base == "claude-code.bat" || base == "claude-code.ps1";
}

bool is_claude_node_script(const std::string& raw_token) {
    if (raw_token.empty() || raw_token[0] == '-') return false;
    const auto norm = normalize_slashes_lower(raw_token);
    const auto base = basename_lower(norm);
    if (base.find("wrapper") != std::string::npos || base.find("install") != std::string::npos) return false;
    if (base == "claude" || base == "claude.js" || base == "claude.mjs" || base == "claude.cjs") return true;
    return norm.find("/@anthropic-ai/claude-code/") != std::string::npos ||
           norm.find("/claude-code/") != std::string::npos;
}

bool command_has_non_interactive_dsh_flag(const std::string& lowered_text) {
    return lowered_text.find("--version") != std::string::npos ||
           lowered_text.find("--help") != std::string::npos ||
           lowered_text.find(" plugin ") != std::string::npos ||
           lowered_text.find(" install") != std::string::npos;
}

bool is_dsh_probe(const std::vector<std::string>& args) {
    for (size_t i = 1; i < args.size(); ++i) {
        const auto a = lower_ascii(args[i]);
        if (a == "--version" || a == "--help" || a.starts_with("--type=")) return true;
        if ((a == "-v" || a == "-h") && args.size() == 2) return true;
        if (i == 1 && (a == "plugin" || a == "plugins" || a == "install" || a == "uninstall")) return true;
    }
    return false;
}

bool is_dsh_script_or_bin_token(const std::string& raw_token) {
    if (raw_token.empty()) return false;
    const auto base = basename_lower(raw_token);
    if (base.find("wrapper") != std::string::npos || base.find("install") != std::string::npos) return false;
    return base == "dsh" || base == "dsh.exe" || base == "dsh.cmd" ||
           base == "dsh.bat" || base == "dsh.ps1" ||
           base == "deepseek harness" || base == "deepseek harness.exe" ||
           base == "deepseek-harness" || base == "deepseek-harness.exe";
}

bool is_dsh_node_script(const std::string& raw_token) {
    if (raw_token.empty() || raw_token[0] == '-') return false;
    const auto norm = normalize_slashes_lower(raw_token);
    const auto base = basename_lower(norm);
    if (base.find("wrapper") != std::string::npos || base.find("install") != std::string::npos) return false;
    if (base == "dsh" || base == "dsh.js" || base == "dsh.mjs" || base == "dsh.cjs") return true;
    return norm.find("/@deepseek-ai/dsh") != std::string::npos ||
           norm.find("/deepseek-harness/") != std::string::npos ||
           norm.find("/dsh/bin/") != std::string::npos ||
           norm.find("/dsh/dist/") != std::string::npos;
}

bool is_dsh_npx_invocation(const std::string& combined_low) {
    const auto first = basename_lower(extract_first_command_token(combined_low));
    const bool is_npx = (first == "npx" || first == "npx.cmd" || first == "npx.ps1" ||
                         first == "pnpx" || first == "pnpx.cmd" || first == "pnpx.ps1" ||
                         first == "bunx" || first == "bunx.exe");
    if (!is_npx) return false;
    return combined_low.find("@deepseek-ai/dsh") != std::string::npos &&
           !command_has_non_interactive_dsh_flag(combined_low);
}

bool is_deepseek_harness_proc(const ProcEntry& p) {
    if (is_dsh_probe(p.args)) return false;
    const auto exe = strip_exe_suffix(lower_ascii(p.exe_name));
    const auto comm = strip_exe_suffix(lower_ascii(p.comm));
    const auto path_l = normalize_slashes_lower(p.exe_path);

    if (exe.find("helper") != std::string::npos || comm.find("helper") != std::string::npos) {
        return false;
    }

    if (!is_shell_or_interpreter(p.exe_path) && !is_shell_name(exe)) {
        if (exe == "deepseek harness" || exe == "deepseek-harness" || exe == "deepseek_harness" ||
            exe == "dsh" || comm == "deepseek harness" || comm == "deepseek-harness" ||
            comm == "deepseek_harness" || comm == "dsh" ||
            path_l.find("/deepseek harness.app/contents/macos/") != std::string::npos) {
            return true;
        }
    }

    if (is_js_runtime_name(exe) || is_js_runtime_name(comm)) {
        for (size_t i = 1; i < p.args.size(); ++i) {
            if (p.args[i] == "--") break;
            if (is_dsh_node_script(p.args[i])) return true;
        }
        return false;
    }

    if (is_powershell_name(exe) || is_powershell_name(comm) || is_cmd_name(exe) || is_cmd_name(comm)) {
        for (size_t i = 1; i < p.args.size(); ++i) {
            const auto low = lower_ascii(p.args[i]);
            if (low == "-file" || low == "-f") {
                if (i + 1 < p.args.size()) {
                    const auto next_low = lower_ascii(p.args[i + 1]);
                    if (is_dsh_script_or_bin_token(p.args[i + 1]) &&
                        !command_has_non_interactive_dsh_flag(next_low)) {
                        return true;
                    }
                }
                continue;
            }
            if (low == "-command" || low == "-c" || low == "/c" || low == "/k") {
                if (i + 1 < p.args.size()) {
                    std::string combined;
                    for (size_t j = i + 1; j < p.args.size(); ++j) {
                        if (!combined.empty()) combined.push_back(' ');
                        combined += p.args[j];
                    }
                    const auto combined_low = lower_ascii(combined);
                    if (command_has_non_interactive_dsh_flag(combined_low)) return false;
                    if (is_dsh_script_or_bin_token(extract_first_command_token(combined))) return true;
                    if (is_dsh_npx_invocation(combined_low)) return true;
                }
                break;
            }
            if (!low.empty() && low[0] != '-' && low[0] != '/') {
                const auto norm = normalize_slashes_lower(p.args[i]);
                if ((norm.ends_with(".ps1") || norm.ends_with(".cmd") || norm.ends_with(".bat") || norm.ends_with(".exe")) &&
                    is_dsh_script_or_bin_token(p.args[i])) {
                    return true;
                }
            }
        }
    }

    return false;
}

bool is_claude_cli_proc(const ProcEntry& p) {
    if (is_claude_probe(p.args)) return false;
    const auto exe = strip_exe_suffix(lower_ascii(p.exe_name));
    const auto comm = strip_exe_suffix(lower_ascii(p.comm));
    const auto path_l = normalize_slashes_lower(p.exe_path);

    if (path_l.find("/claude.app/") != std::string::npos ||
        exe.find("helper") != std::string::npos || comm.find("helper") != std::string::npos) {
        return false;
    }

    if (!is_shell_or_interpreter(p.exe_path) && !is_shell_name(exe)) {
        if (exe == "claude" || exe == "claude-code" || exe == "claude_code" ||
            comm == "claude" || comm == "claude-code" || comm == "claude_code" ||
            is_claude_versioned_native_path(p.exe_path)) {
            return true;
        }
    }

    if (is_js_runtime_name(exe) || is_js_runtime_name(comm)) {
        for (size_t i = 1; i < p.args.size(); ++i) {
            if (p.args[i] == "--") break;
            if (is_claude_node_script(p.args[i])) return true;
        }
        return false;
    }

    if (is_powershell_name(exe) || is_powershell_name(comm) || is_cmd_name(exe) || is_cmd_name(comm)) {
        for (size_t i = 1; i < p.args.size(); ++i) {
            const auto low = lower_ascii(p.args[i]);
            if (low == "-file" || low == "-f") {
                if (i + 1 < p.args.size()) {
                    const auto next_low = lower_ascii(p.args[i + 1]);
                    if (is_claude_script_or_bin_token(p.args[i + 1]) &&
                        !command_has_non_interactive_claude_flag(next_low)) {
                        return true;
                    }
                }
                continue;
            }
            if (low == "-command" || low == "-c" || low == "/c" || low == "/k") {
                if (i + 1 < p.args.size()) {
                    std::string combined;
                    for (size_t j = i + 1; j < p.args.size(); ++j) {
                        if (!combined.empty()) combined.push_back(' ');
                        combined += p.args[j];
                    }
                    const auto combined_low = lower_ascii(combined);
                    if (command_has_non_interactive_claude_flag(combined_low)) return false;
                    if (is_claude_script_or_bin_token(extract_first_command_token(combined))) return true;
                }
                break;
            }
            if (!low.empty() && low[0] != '-' && low[0] != '/') {
                const auto norm = normalize_slashes_lower(p.args[i]);
                if ((norm.ends_with(".ps1") || norm.ends_with(".cmd") || norm.ends_with(".bat") || norm.ends_with(".exe")) &&
                    is_claude_script_or_bin_token(p.args[i])) {
                    return true;
                }
            }
        }
    }

    return false;
}

bool is_agy_cli_proc(const ProcEntry& p) {
    if (is_agy_usage_probe(p.args)) return false;
    const auto exe = strip_exe_suffix(lower_ascii(p.exe_name));
    const auto comm = strip_exe_suffix(lower_ascii(p.comm));

    if (!is_shell_or_interpreter(p.exe_path) && !is_shell_name(exe)) {
        if (exe == "agy" || exe == "agy-real" || exe == "agy.real" ||
            exe == "agy-cli" || exe == "agy_cli" ||
            exe == "antigravity-cli" || exe == "antigravity_cli" ||
            comm == "agy" || comm == "agy-real" || comm == "agy.real" ||
            comm == "agy-cli" || comm == "agy_cli" ||
            comm == "antigravity-cli" || comm == "antigravity_cli") {
            return true;
        }
    }

    if (is_js_runtime_name(exe) || is_js_runtime_name(comm)) {
        for (size_t i = 1; i < p.args.size(); ++i) {
            if (p.args[i] == "--") break;
            if (is_agy_node_script(p.args[i])) return true;
        }
        return false;
    }

    if (is_powershell_name(exe) || is_powershell_name(comm) || is_cmd_name(exe) || is_cmd_name(comm)) {
        for (size_t i = 1; i < p.args.size(); ++i) {
            const auto low = lower_ascii(p.args[i]);
            if (low == "-file" || low == "-f") {
                if (i + 1 < p.args.size()) {
                    const auto next_low = lower_ascii(p.args[i + 1]);
                    if (is_agy_script_or_bin_token(p.args[i + 1]) && !command_has_non_interactive_agy_flag(next_low)) {
                        return true;
                    }
                }
                continue;
            }
            if (low == "-command" || low == "-c" || low == "/c" || low == "/k") {
                if (i + 1 < p.args.size()) {
                    std::string combined;
                    for (size_t j = i + 1; j < p.args.size(); ++j) {
                        if (!combined.empty()) combined.push_back(' ');
                        combined += p.args[j];
                    }
                    const auto combined_low = lower_ascii(combined);
                    if (command_has_non_interactive_agy_flag(combined_low)) return false;
                    const auto first_tok = extract_first_command_token(combined);
                    if (is_agy_script_or_bin_token(first_tok)) return true;
                }
                break;
            }
            if (!low.empty() && low[0] != '-' && low[0] != '/') {
                const auto norm = normalize_slashes_lower(p.args[i]);
                if ((norm.ends_with(".ps1") || norm.ends_with(".cmd") || norm.ends_with(".bat") || norm.ends_with(".exe")) &&
                    is_agy_script_or_bin_token(p.args[i])) {
                    return true;
                }
            }
        }
    }

    return false;
}

bool is_agy_app_proc(const ProcEntry& p) {
    const auto exe = strip_exe_suffix(lower_ascii(p.exe_name));
    const auto comm = strip_exe_suffix(lower_ascii(p.comm));
    const auto path_l = normalize_slashes_lower(p.exe_path);
    if (exe == "antigravity" || comm == "antigravity" ||
        exe == "antigravity-app" || comm == "antigravity-app" ||
        path_l.find("/antigravity.app/contents/macos/") != std::string::npos) {
        if (exe.find("helper") != std::string::npos || comm.find("helper") != std::string::npos) return false;
        for (size_t i = 1; i < p.args.size(); ++i) {
            if (p.args[i].starts_with("--type=")) return false;
        }
        return true;
    }
    if (exe == "language_server" || comm == "language_server" ||
        exe.starts_with("language_server_") || comm.starts_with("language_server_")) {
        bool has_antigravity_ide = false;
        for (const auto& a : p.args) {
            if (a == "antigravity" || a.find("override_ide_name") != std::string::npos) {
                has_antigravity_ide = true;
            }
        }
        return has_antigravity_ide;
    }
    return false;
}

bool has_codex_server_arg(const std::vector<std::string>& args) {
    for (size_t i = 1; i < args.size(); ++i) {
        const auto a = lower_ascii(args[i]);
        if (a == "app-server" || a == "exec-server" ||
            a.find("app-server") != std::string::npos || a.find("exec-server") != std::string::npos) {
            return true;
        }
    }
    return false;
}

bool is_codex_cli_proc(const ProcEntry& p) {
    if (has_codex_server_arg(p.args)) return false;
    const auto exe = strip_exe_suffix(lower_ascii(p.exe_name));
    const auto comm = strip_exe_suffix(lower_ascii(p.comm));

    if (!is_shell_or_interpreter(p.exe_path) && !is_shell_name(exe)) {
        if (exe == "codex" || comm == "codex") return true;
    }

    if (is_js_runtime_name(exe) || is_js_runtime_name(comm)) {
        for (size_t i = 1; i < p.args.size(); ++i) {
            if (p.args[i] == "--") break;
            if (is_codex_node_script(p.args[i])) return true;
        }
        return false;
    }

    if (is_powershell_name(exe) || is_powershell_name(comm) || is_cmd_name(exe) || is_cmd_name(comm)) {
        for (size_t i = 1; i < p.args.size(); ++i) {
            const auto low = lower_ascii(p.args[i]);
            if (low == "-file" || low == "-f") {
                if (i + 1 < p.args.size() && is_codex_script_or_bin_token(p.args[i + 1])) return true;
                continue;
            }
            if (low == "-command" || low == "-c" || low == "/c" || low == "/k") {
                if (i + 1 < p.args.size()) {
                    std::string combined;
                    for (size_t j = i + 1; j < p.args.size(); ++j) {
                        if (!combined.empty()) combined.push_back(' ');
                        combined += p.args[j];
                    }
                    const auto combined_low = lower_ascii(combined);
                    if (combined_low.find("app-server") != std::string::npos ||
                        combined_low.find("exec-server") != std::string::npos ||
                        combined_low.find("--version") != std::string::npos ||
                        combined_low.find("--help") != std::string::npos) {
                        return false;
                    }
                    if (is_codex_script_or_bin_token(extract_first_command_token(combined))) return true;
                }
                break;
            }
            if (!low.empty() && low[0] != '-' && low[0] != '/') {
                const auto norm = normalize_slashes_lower(p.args[i]);
                if ((norm.ends_with(".ps1") || norm.ends_with(".cmd") || norm.ends_with(".bat") || norm.ends_with(".exe")) &&
                    is_codex_script_or_bin_token(p.args[i])) {
                    return true;
                }
            }
        }
    }

    return false;
}

bool is_codex_app_proc(const ProcEntry& p, pid_t ignore_pid) {
    if (ignore_pid > 0 && p.ppid == ignore_pid) return false;
    const auto exe = lower_ascii(p.exe_name);
    const auto comm = lower_ascii(p.comm);
    const auto path_l = lower_ascii(p.exe_path);

    if (exe == "chatgpt" || exe == "codex-desktop" ||
        path_l.find("/usr/lib/chatgpt/chatgpt") != std::string::npos ||
        path_l.find("/chatgpt.app/contents/macos/") != std::string::npos ||
        path_l.find("/codex.app/contents/macos/") != std::string::npos) {
        if (exe.find("helper") != std::string::npos || comm.find("helper") != std::string::npos) return false;
        for (size_t i = 1; i < p.args.size(); ++i) {
            if (p.args[i].starts_with("--type=")) return false;
        }
        return true;
    }

    for (const auto& a : p.args) {
        if (lower_ascii(a).find("--user-data-dir=") != std::string::npos &&
            lower_ascii(a).find("/codex") != std::string::npos) {
            for (size_t i = 1; i < p.args.size(); ++i) {
                if (p.args[i].starts_with("--type=")) return false;
            }
            return true;
        }
    }

    // IDE-hosted Codex app-server (e.g., VS Code Codex extension or Codex Desktop)
    if (exe == "codex" || comm == "codex") {
        bool is_app_server = false;
        bool is_managed_daemon = false;
        bool is_stdio_probe = false;
        for (size_t i = 1; i < p.args.size(); ++i) {
            if (p.args[i] == "app-server") is_app_server = true;
            if (p.args[i] == "daemon" || p.args[i] == "--managed-daemon" || p.args[i] == "pid-update-loop") {
                is_managed_daemon = true;
            }
            if (p.args[i] == "stdio://") is_stdio_probe = true;
        }
        if (is_app_server && !is_managed_daemon && !is_stdio_probe) {
            // Only count if hosted by an IDE/Desktop parent (not an orphan or daemon).
            if (path_l.find("/chatgpt/") != std::string::npos || path_l.find("chatgpt.app") != std::string::npos ||
                path_l.find("codex.app") != std::string::npos || path_l.find("vscode") != std::string::npos ||
                path_l.find("visual studio code.app") != std::string::npos ||
                path_l.find("antigravity") != std::string::npos || path_l.find("cursor") != std::string::npos) {
                return true;
            }
        }
    }

    return false;
}

std::vector<ProcEntry> scan_proc(const fs::path& proc_root, bool inspect_console_hosts = true) {
    std::vector<ProcEntry> entries;
#ifdef _WIN32
    (void)proc_root;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return entries;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            ProcEntry entry;
            entry.pid = static_cast<pid_t>(pe.th32ProcessID);
            entry.ppid = static_cast<pid_t>(pe.th32ParentProcessID);
            const std::string raw_name = wide_to_utf8(pe.szExeFile);
            entry.exe_name = strip_exe_ext(raw_name);
            entry.comm = entry.exe_name;
            const auto low = lower_ascii(entry.exe_name);
            const bool interesting =
                (low == "antigravity" || low == "antigravity-app" ||
                 low == "antigravity-cli" || low == "antigravity_cli" ||
                 low == "agy" || low == "agy-real" || low == "agy.real" ||
                 low == "agy-cli" || low == "agy_cli" ||
                 low == "codex" || low == "codex-desktop" ||
                 low == "claude" || low == "claude-code" || low == "claude_code" ||
                 low == "deepseek harness" || low == "deepseek-harness" || low == "deepseek_harness" ||
                 low == "dsh" ||
                 low == "chatgpt" || low == "code" || low == "cursor" ||
                 low == "node" || low == "nodejs" || low == "bun" || low == "deno" ||
                 low == "powershell" || low == "pwsh" || low == "cmd" ||
                 (inspect_console_hosts &&
                  (low == "conhost" || low == "openconsole" ||
                   low == "windowsterminal" || low == "wt")) ||
                 low.starts_with("language_server"));
            if (interesting) {
                HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pe.th32ProcessID);
                if (!hp) hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
                if (hp) {
                    std::wstring full(1024, L'\0');
                    DWORD sz = static_cast<DWORD>(full.size());
                    if (QueryFullProcessImageNameW(hp, 0, full.data(), &sz)) {
                        full.resize(sz);
                        entry.exe_path = wide_to_utf8(full);
                        std::replace(entry.exe_path.begin(), entry.exe_path.end(), '\\', '/');
                    }
                    WinPebInfo peb;
                    if (read_win32_peb(hp, peb)) {
                        entry.args = std::move(peb.args);
                    }
                    CloseHandle(hp);
                }
            }
            entries.push_back(std::move(entry));
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
#else
#ifdef __APPLE__
    // On macOS, use native libproc/sysctl for live process scans ("/proc"),
    // while keeping directory-based scanning for synthetic proc_root unit tests.
    if (proc_root == "/proc") {
        return scan_macos_native_procs();
    }
#endif
    std::error_code ec;
    fs::directory_iterator it(proc_root, fs::directory_options::skip_permission_denied, ec), end;
    if (ec) return entries;
    const uid_t uid = getuid();
    while (it != end) {
        ProcEntry entry;
        if (read_proc_entry(it->path(), uid, entry)) {
            entries.push_back(std::move(entry));
        }
        it.increment(ec);
        if (ec) break;
    }
#endif
    return entries;
}

std::unordered_set<pid_t> build_ignored_pids(const std::vector<ProcEntry>& entries, pid_t ignore_pid) {
    std::unordered_set<pid_t> ignored;
    if (ignore_pid <= 0) return ignored;
    std::unordered_map<pid_t, std::vector<pid_t>> children;
    for (const auto& e : entries) {
        children[e.ppid].push_back(e.pid);
    }
    std::queue<pid_t> q;
    q.push(ignore_pid);
    ignored.insert(ignore_pid);
    while (!q.empty()) {
        const pid_t cur = q.front();
        q.pop();
        if (auto it = children.find(cur); it != children.end()) {
            for (pid_t ch : it->second) {
                if (ignored.insert(ch).second) q.push(ch);
            }
        }
    }
    return ignored;
}

pid_t resolve_console_host_root(pid_t root_pid,
                                const std::vector<ProcEntry>& entries,
                                const std::unordered_map<pid_t, size_t>& by_pid) {
    auto self_it = by_pid.find(root_pid);
    if (self_it == by_pid.end()) return root_pid;
    const auto& self = entries[self_it->second];
    if (!is_console_host_name(self.exe_name) && !is_console_host_name(self.comm)) {
        return root_pid;
    }
    // On Windows classic consoles (conhost.exe / OpenConsole.exe), the console host owns
    // the window HWND while being a CHILD of the hosted shell (powershell.exe / pwsh.exe / cmd.exe).
    // Climb to that parent shell/CLI/terminal so siblings like agy.exe/codex.exe are discovered.
    auto parent_it = by_pid.find(self.ppid);
    if (parent_it == by_pid.end()) return root_pid;
    const auto& parent = entries[parent_it->second];
    if (is_shell_name(parent.exe_name) || is_shell_name(parent.comm) ||
        is_terminal_host_name(parent.exe_name) || is_terminal_host_name(parent.comm) ||
        is_agy_cli_proc(parent) || is_codex_cli_proc(parent) ||
        is_claude_cli_proc(parent) || is_deepseek_harness_proc(parent)) {
        return parent.pid;
    }
    return root_pid;
}

std::optional<std::string> read_single_pid_cwd(pid_t pid, const fs::path& proc_root) {
#ifdef _WIN32
    (void)proc_root;
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, static_cast<DWORD>(pid));
    if (hp) {
        WinPebInfo peb;
        const bool ok = read_win32_peb(hp, peb);
        CloseHandle(hp);
        if (ok && !peb.cwd.empty()) return peb.cwd;
    }
    return std::nullopt;
#else
#ifdef __APPLE__
    if (proc_root == "/proc") {
        struct proc_vnodepathinfo vpi{};
        const int sz = proc_pidinfo(pid, PROC_PIDVNODEPATHINFO, 0, &vpi, sizeof(vpi));
        if (sz == static_cast<int>(sizeof(vpi)) && vpi.pvi_cdir.vip_path[0] != '\0') {
            return std::string(vpi.pvi_cdir.vip_path);
        }
        return std::nullopt;
    }
#endif
    std::error_code ec;
    auto target = fs::read_symlink(proc_root / std::to_string(pid) / "cwd", ec);
    if (!ec && !target.empty()) {
        return target.string();
    }
    return std::nullopt;
#endif
}

} // namespace

ProcessSnapshot detect_processes(const fs::path& proc_root, pid_t ignore_pid) {
    ProcessSnapshot snap;
    const auto entries = scan_proc(proc_root, false);
    const auto ignored = build_ignored_pids(entries, ignore_pid);
    for (const auto& p : entries) {
        if (ignored.contains(p.pid)) continue;
        if (!snap.antigravity_app && is_agy_app_proc(p)) snap.antigravity_app = true;
        if (!snap.antigravity_cli && is_agy_cli_proc(p)) snap.antigravity_cli = true;
        if (!snap.codex_app && is_codex_app_proc(p, ignore_pid)) snap.codex_app = true;
        if (!snap.codex_cli && is_codex_cli_proc(p)) snap.codex_cli = true;
        if (!snap.claude_cli && is_claude_cli_proc(p)) snap.claude_cli = true;
        if (!snap.deepseek_harness && is_deepseek_harness_proc(p)) snap.deepseek_harness = true;
    }
    return snap;
}

namespace {

class AsyncProcessMonitor {
public:
    ~AsyncProcessMonitor() { stop(); }

    void start(pid_t ignore_pid) {
        std::lock_guard<std::mutex> lock(mutex_);
        ignore_pid_ = ignore_pid;
        if (running_) return;
        stop_requested_ = false;
        running_ = true;
        has_snapshot_ = false;
        thread_ = std::thread([this] { run(); });
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!running_) return;
            stop_requested_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
        std::lock_guard<std::mutex> lock(mutex_);
        running_ = false;
        has_snapshot_ = false;
    }

    std::optional<ProcessSnapshot> latest(pid_t ignore_pid) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_ || !has_snapshot_ || ignore_pid != ignore_pid_) return std::nullopt;
        return snapshot_;
    }

private:
    void run() {
        for (;;) {
            pid_t ignore = -1;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (stop_requested_) break;
                ignore = ignore_pid_;
            }
            const ProcessSnapshot snap = detect_processes("/proc", ignore);
            {
                std::unique_lock<std::mutex> lock(mutex_);
                snapshot_ = snap;
                has_snapshot_ = true;
                if (stop_requested_) break;
                cv_.wait_for(lock, std::chrono::milliseconds(600), [this] { return stop_requested_; });
                if (stop_requested_) break;
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    std::thread thread_;
    pid_t ignore_pid_{-1};
    ProcessSnapshot snapshot_{};
    bool running_{false};
    bool stop_requested_{false};
    bool has_snapshot_{false};
};

AsyncProcessMonitor& async_proc_monitor() {
    static AsyncProcessMonitor instance;
    return instance;
}

} // namespace

void start_async_process_monitor(pid_t ignore_pid) {
    async_proc_monitor().start(ignore_pid);
}

void stop_async_process_monitor() {
    async_proc_monitor().stop();
}

ProcessSnapshot detect_processes_fast(pid_t ignore_pid) {
    if (auto cached = async_proc_monitor().latest(ignore_pid)) {
        return *cached;
    }
    return detect_processes("/proc", ignore_pid);
}

std::optional<EnvKind> detect_terminal_ai_env(pid_t root_pid, const fs::path& proc_root, pid_t ignore_pid) {
    if (root_pid <= 0) return std::nullopt;
    const auto entries = scan_proc(proc_root);
    const auto ignored = build_ignored_pids(entries, ignore_pid);
    std::unordered_map<pid_t, std::vector<size_t>> children;
    std::unordered_map<pid_t, size_t> by_pid;
    for (size_t i = 0; i < entries.size(); ++i) {
        by_pid[entries[i].pid] = i;
        children[entries[i].ppid].push_back(i);
    }

    const pid_t start_pid = resolve_console_host_root(root_pid, entries, by_pid);

    std::queue<pid_t> q;
    std::unordered_set<pid_t> visited;
    q.push(start_pid);
    visited.insert(start_pid);
    while (!q.empty()) {
        pid_t cur = q.front();
        q.pop();
        if (ignored.contains(cur)) continue;
        if (auto self_it = by_pid.find(cur); self_it != by_pid.end()) {
            const auto& p = entries[self_it->second];
            if (is_agy_cli_proc(p)) return EnvKind::ANTIGRAVITY_CLI;
            if (is_codex_cli_proc(p)) return EnvKind::CODEX_CLI;
            if (is_claude_cli_proc(p)) return EnvKind::CLAUDE_CLI;
            if (is_deepseek_harness_proc(p)) return EnvKind::DEEPSEEK_HARNESS;
        }
        if (auto ch_it = children.find(cur); ch_it != children.end()) {
            for (size_t idx : ch_it->second) {
                if (visited.insert(entries[idx].pid).second) {
                    q.push(entries[idx].pid);
                }
            }
        }
    }
    return std::nullopt;
}

std::optional<EnvKind> detect_detached_terminal_ai_env(const std::string& wm_class,
                                                       const std::string& title,
                                                       const fs::path& proc_root,
                                                       pid_t ignore_pid) {
    const auto cls = strip_exe_suffix(lower_ascii(wm_class));
    const auto title_l = lower_ascii(title);

    const bool class_is_win_term =
        cls == "windowsterminal" || cls == "wt" || cls == "openconsole" || cls == "conhost" ||
        cls == "powershell" || cls == "pwsh" || cls == "powershell_ise" || cls == "windowspowershell" ||
        cls == "cmd" || cls == "consolewindowclass" || cls == "cascadia_hosting_window_class";
    const bool hints_powershell =
        cls == "powershell" || cls == "pwsh" || cls == "powershell_ise" || cls == "windowspowershell" ||
        title_l.find("powershell") != std::string::npos || title_l.find("pwsh") != std::string::npos;
    const bool hints_cmd =
        cls == "cmd" || title_l.find("command prompt") != std::string::npos ||
        title_l.find("cmd.exe") != std::string::npos || title_l.find("командная строка") != std::string::npos;

    if (!class_is_win_term && !hints_powershell && !hints_cmd) {
        return std::nullopt;
    }

    const auto entries = scan_proc(proc_root);
    const auto ignored = build_ignored_pids(entries, ignore_pid);
    std::unordered_map<pid_t, size_t> by_pid;
    for (size_t i = 0; i < entries.size(); ++i) {
        by_pid[entries[i].pid] = i;
    }

    bool agy_ps = false, codex_ps = false, claude_ps = false, dsh_ps = false;
    bool agy_cmd = false, codex_cmd = false, claude_cmd = false, dsh_cmd = false;
    bool agy_any = false, codex_any = false, claude_any = false, dsh_any = false;

    for (const auto& p : entries) {
        if (ignored.contains(p.pid)) continue;
        const bool is_agy = is_agy_cli_proc(p);
        const bool is_codex = !is_agy && is_codex_cli_proc(p);
        const bool is_claude = !is_agy && !is_codex && is_claude_cli_proc(p);
        const bool is_dsh = !is_agy && !is_codex && !is_claude && is_deepseek_harness_proc(p);
        if (!is_agy && !is_codex && !is_claude && !is_dsh) continue;

        bool under_ide = false;
        bool under_ps = is_powershell_name(p.exe_name) || is_powershell_name(p.comm);
        bool under_cmd = is_cmd_name(p.exe_name) || is_cmd_name(p.comm);
        pid_t cur = p.ppid;
        for (int depth = 0; depth < 8 && cur > 0; ++depth) {
            auto it = by_pid.find(cur);
            if (it == by_pid.end()) break;
            const auto& anc = entries[it->second];
            if (is_ide_host_name(anc.exe_name) || is_ide_host_name(anc.comm)) {
                under_ide = true;
                break;
            }
            if (is_powershell_name(anc.exe_name) || is_powershell_name(anc.comm)) under_ps = true;
            if (is_cmd_name(anc.exe_name) || is_cmd_name(anc.comm)) under_cmd = true;
            if (anc.ppid == cur) break;
            cur = anc.ppid;
        }
        if (under_ide) continue;

        if (is_agy) {
            agy_any = true;
            if (under_ps) agy_ps = true;
            if (under_cmd) agy_cmd = true;
        } else if (is_codex) {
            codex_any = true;
            if (under_ps) codex_ps = true;
            if (under_cmd) codex_cmd = true;
        } else if (is_claude) {
            claude_any = true;
            if (under_ps) claude_ps = true;
            if (under_cmd) claude_cmd = true;
        } else if (is_dsh) {
            dsh_any = true;
            if (under_ps) dsh_ps = true;
            if (under_cmd) dsh_cmd = true;
        }
    }

    auto unique_match = [](bool agy, bool codex, bool claude, bool dsh) -> std::optional<EnvKind> {
        const int count = (agy ? 1 : 0) + (codex ? 1 : 0) + (claude ? 1 : 0) + (dsh ? 1 : 0);
        if (count != 1) return std::nullopt;
        if (agy) return EnvKind::ANTIGRAVITY_CLI;
        if (codex) return EnvKind::CODEX_CLI;
        if (claude) return EnvKind::CLAUDE_CLI;
        return EnvKind::DEEPSEEK_HARNESS;
    };

    if (hints_powershell) {
        if (agy_ps || codex_ps || claude_ps || dsh_ps) return unique_match(agy_ps, codex_ps, claude_ps, dsh_ps);
    }
    if (hints_cmd) {
        if (agy_cmd || codex_cmd || claude_cmd || dsh_cmd) return unique_match(agy_cmd, codex_cmd, claude_cmd, dsh_cmd);
    }
    return unique_match(agy_any, codex_any, claude_any, dsh_any);
}

std::optional<std::string> get_process_cwd(pid_t pid, const fs::path& proc_root) {
    if (pid <= 0) return std::nullopt;
    const auto entries = scan_proc(proc_root);
    std::unordered_map<pid_t, std::vector<pid_t>> children;
    std::unordered_map<pid_t, size_t> by_pid;
    for (size_t i = 0; i < entries.size(); ++i) {
        by_pid[entries[i].pid] = i;
        children[entries[i].ppid].push_back(entries[i].pid);
    }

    const pid_t start_pid = resolve_console_host_root(pid, entries, by_pid);

    // Prefer AI CLI descendant cwd first, then deepest child shell cwd, skipping conhost/openconsole.
    std::queue<pid_t> q;
    std::unordered_set<pid_t> visited;
    q.push(start_pid);
    visited.insert(start_pid);
    std::vector<pid_t> order;
    while (!q.empty()) {
        pid_t cur = q.front();
        q.pop();
        order.push_back(cur);
        if (auto it = children.find(cur); it != children.end()) {
            for (pid_t ch : it->second) {
                if (visited.insert(ch).second) q.push(ch);
            }
        }
    }

    // First pass: prefer running AI CLI process CWD
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        auto pit = by_pid.find(*it);
        if (pit == by_pid.end()) continue;
        const auto& p = entries[pit->second];
        if (is_agy_cli_proc(p) || is_codex_cli_proc(p) || is_claude_cli_proc(p) || is_deepseek_harness_proc(p)) {
            if (auto cwd = read_single_pid_cwd(*it, proc_root)) return cwd;
        }
    }

    // Second pass: deepest non-console-host process CWD
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        if (auto pit = by_pid.find(*it); pit != by_pid.end()) {
            const auto& p = entries[pit->second];
            if (is_console_host_name(p.exe_name) || is_console_host_name(p.comm)) continue;
        }
        if (auto cwd = read_single_pid_cwd(*it, proc_root)) return cwd;
    }

    return read_single_pid_cwd(pid, proc_root);
}

std::optional<std::string> get_ai_cli_cwd(EnvKind env, const fs::path& proc_root, pid_t ignore_pid) {
    if (env != EnvKind::ANTIGRAVITY_CLI && env != EnvKind::CODEX_CLI &&
        env != EnvKind::CLAUDE_CLI && env != EnvKind::DEEPSEEK_HARNESS) return std::nullopt;
    const auto entries = scan_proc(proc_root);
    const auto ignored = build_ignored_pids(entries, ignore_pid);
    for (const auto& p : entries) {
        if (ignored.contains(p.pid)) continue;
        const bool match = (env == EnvKind::ANTIGRAVITY_CLI) ? is_agy_cli_proc(p)
                         : (env == EnvKind::CODEX_CLI) ? is_codex_cli_proc(p)
                         : (env == EnvKind::CLAUDE_CLI) ? is_claude_cli_proc(p)
                         : is_deepseek_harness_proc(p);
        if (!match) continue;
        if (auto cwd = read_single_pid_cwd(p.pid, proc_root)) return cwd;
    }
    return std::nullopt;
}

bool is_pid_alive(pid_t pid, const fs::path& proc_root) {
    if (pid <= 0) return false;
#ifdef _WIN32
    (void)proc_root;
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!hp) return false;
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(hp, &code) && code == STILL_ACTIVE;
    CloseHandle(hp);
    return alive;
#else
#ifdef __APPLE__
    if (proc_root == "/proc") {
        struct proc_bsdinfo bsd{};
        if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &bsd, sizeof(bsd)) != static_cast<int>(sizeof(bsd))) {
            return false;
        }
        return bsd.pbi_status != SZOMB;
    }
#endif
    std::error_code ec;
    if (!fs::exists(proc_root / std::to_string(pid), ec)) return false;
    std::ifstream status(proc_root / std::to_string(pid) / "status");
    if (!status) return false;
    std::string line;
    while (std::getline(status, line)) {
        if (line.starts_with("State:") && line.find('Z') != std::string::npos) return false;
    }
    return true;
#endif
}

bool is_window_class_running(const std::string& wm_class, const fs::path& proc_root) {
    if (wm_class.empty()) return false;
    const auto target = lower_ascii(wm_class);
    for (const auto& p : scan_proc(proc_root)) {
        const auto exe = lower_ascii(p.exe_name);
        const auto comm = lower_ascii(p.comm);
        if (exe == target || comm == target ||
            exe.find(target) != std::string::npos || comm.find(target) != std::string::npos) {
            return true;
        }
    }
    return false;
}

} // namespace aigirl
