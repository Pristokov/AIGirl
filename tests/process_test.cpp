#include "process.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

int main() {
    char pattern[] = "/tmp/aigirl-process-XXXXXX";
    auto* dir = mkdtemp(pattern);
    if (!dir) return 1;
    fs::path root(dir);
    auto expect = [&](bool condition, const char* message) { if (!condition) throw std::runtime_error(message); };

    auto add = [&](const char* pid, const char* ppid, const char* exe_target, const char* comm_name,
                   std::vector<std::string> args, bool zombie = false) {
        const auto path = root / pid;
        fs::create_directory(path);
        fs::create_symlink(exe_target, path / "exe");
        std::ofstream(path / "comm") << comm_name << '\n';
        std::ofstream(path / "status") << (zombie ? "State:\tZ (zombie)\n" : "State:\tS (sleeping)\n")
                                       << "PPid:\t" << ppid << '\n';
        std::ofstream cmdline(path / "cmdline", std::ios::binary);
        for (const auto& arg : args) cmdline << arg << '\0';
    };

    try {
        expect(!aigirl::detect_processes(root).has_any(), "empty process list");

        // Managed daemon / stdio probe must not trigger codex_app or codex_cli
        add("100", "1", "/opt/codex/bin/codex", "codex", {"codex", "app-server", "daemon"});
        add("101", "1", "/opt/codex/bin/codex", "codex", {"codex", "app-server", "--managed-daemon"});
        expect(!aigirl::detect_processes(root).has_any(), "background daemons must not count");

        // Antigravity renderer child should not count without main or language_server, main does count
        add("200", "1", "/opt/Google Antigravity/antigravity", "antigravity", {"antigravity"});
        expect(aigirl::detect_processes(root).antigravity_app, "Antigravity App detected");

        // ChatGPT / Codex desktop app
        add("300", "1", "/usr/lib/chatgpt/ChatGPT", "ChatGPT", {"/usr/lib/chatgpt/ChatGPT"});
        expect(aigirl::detect_processes(root).codex_app, "Codex Desktop App detected");

        // Terminal hosting zsh -> codex CLI
        add("400", "1", "/usr/bin/kitty", "kitty", {"kitty"});
        add("401", "400", "/usr/bin/zsh", "zsh", {"zsh"});
        add("402", "401", "/home/u/.local/bin/codex", "codex", {"codex"});
        expect(aigirl::detect_processes(root).codex_cli, "Codex CLI detected");
        expect(aigirl::detect_terminal_ai_env(400, root) == aigirl::EnvKind::CODEX_CLI, "terminal child codex detected");

        // Terminal hosting bash -> agy-real CLI
        add("500", "1", "/usr/bin/kitty", "kitty", {"kitty"});
        add("501", "500", "/usr/bin/bash", "bash", {"bash"});
        add("502", "501", "/home/u/.local/bin/agy-real", "agy-real", {"agy-real"});
        expect(aigirl::detect_processes(root).antigravity_cli, "Antigravity CLI detected");
        expect(aigirl::detect_terminal_ai_env(500, root) == aigirl::EnvKind::ANTIGRAVITY_CLI, "terminal child agy detected");

        // --- PowerShell / Windows console host / DefTerm / Node / probe isolation tests ---
        fs::remove_all(root);
        fs::create_directory(root);

        // Plain interactive PowerShell / pwsh / install.ps1 must NOT false-positive
        add("600", "1", "/win/powershell.exe", "powershell", {"powershell.exe"});
        add("601", "1", "/win/pwsh.exe", "pwsh", {"pwsh.exe", "-NoLogo"});
        add("602", "1", "/win/powershell.exe", "powershell", {"powershell.exe", "-File", "C:\\tmp\\install.ps1"});
        expect(!aigirl::detect_processes(root).has_any(), "plain PowerShell or install.ps1 must not trigger CLI");

        // Quota probe `agy usage --output-format json` and `-p /usage` must NOT trigger antigravity_cli
        add("610", "1", "/win/agy.exe", "agy", {"agy.exe", "usage", "--output-format", "json"});
        add("611", "1", "/win/agy.exe", "agy", {"agy.exe", "--log-file", "NUL", "-p", "/usage", "--output-format", "json"});
        expect(!aigirl::detect_processes(root).antigravity_cli, "agy usage probes must not trigger antigravity_cli");

        // Descendants of ignore_pid (e.g. ai-girl -> cmd -> agy) must be ignored
        add("620", "1", "/win/ai-girl.exe", "ai-girl", {"ai-girl.exe"});
        add("621", "620", "/win/cmd.exe", "cmd", {"cmd.exe", "/d", "/c", "agy.cmd"});
        add("622", "621", "/win/agy.exe", "agy", {"agy.exe"});
        expect(!aigirl::detect_processes(root, 620).antigravity_cli, "descendants of ignore_pid must be ignored");

        // Classic Windows PowerShell + conhost.exe (conhost is a CHILD of powershell.exe, sibling of agy.exe!)
        const auto proj_dir = root / "proj_ps";
        const auto sys_dir = root / "System32";
        fs::create_directories(proj_dir);
        fs::create_directories(sys_dir);
        add("700", "1", "/win/explorer.exe", "explorer", {"explorer.exe"});
        add("701", "700", "/win/powershell.exe", "powershell", {"powershell.exe"});
        add("702", "701", "/win/conhost.exe", "conhost", {"conhost.exe"});
        add("703", "701", "/win/agy.exe", "agy", {"agy.exe"});
        fs::create_symlink(sys_dir, root / "702" / "cwd");
        fs::create_symlink(proj_dir, root / "703" / "cwd");
        expect(aigirl::detect_processes(root, 620).antigravity_cli, "PowerShell child agy.exe detected");
        expect(aigirl::detect_terminal_ai_env(702, root, 620) == aigirl::EnvKind::ANTIGRAVITY_CLI,
               "conhost.exe window must climb to parent powershell.exe and find sibling agy.exe");
        expect(aigirl::get_process_cwd(702, root) == proj_dir.string(),
               "conhost.exe CWD must resolve to hosted agy.exe CWD, not System32");

        // Windows 11 Default Terminal handoff: WindowsTerminal.exe is NOT an ancestor of powershell.exe
        add("750", "1", "/win/WindowsTerminal.exe", "WindowsTerminal", {"WindowsTerminal.exe"});
        expect(!aigirl::detect_terminal_ai_env(750, root, 620).has_value(),
               "detached WindowsTerminal has no direct child agy");
        expect(aigirl::detect_detached_terminal_ai_env("WindowsTerminal", "Windows PowerShell", root, 620) ==
                   aigirl::EnvKind::ANTIGRAVITY_CLI,
               "detached WindowsTerminal hosting PowerShell must match running PowerShell agy.exe");
        expect(aigirl::get_ai_cli_cwd(aigirl::EnvKind::ANTIGRAVITY_CLI, root, 620) == proj_dir.string(),
               "get_ai_cli_cwd must return running PowerShell agy.exe CWD");

        // PowerShell 7 (pwsh) running agy.ps1 / -Command agy / Node.js agy wrapper
        fs::remove_all(root);
        fs::create_directory(root);
        add("800", "1", "/win/pwsh.exe", "pwsh", {"pwsh.exe", "-ExecutionPolicy", "Bypass", "-File", "C:\\Users\\u\\AppData\\Roaming\\npm\\agy.ps1"});
        expect(aigirl::detect_processes(root).antigravity_cli, "pwsh -File agy.ps1 detected");

        fs::remove_all(root);
        fs::create_directory(root);
        add("801", "1", "/win/powershell.exe", "powershell", {"powershell.exe", "-Command", "& agy"});
        expect(aigirl::detect_processes(root).antigravity_cli, "powershell -Command agy detected");

        fs::remove_all(root);
        fs::create_directory(root);
        add("802", "1", "/win/node.exe", "node", {"node.exe", "C:\\Users\\u\\AppData\\Roaming\\npm\\node_modules\\@google\\antigravity-cli\\bin\\agy.js"});
        add("803", "1", "/win/node.exe", "node", {"node.exe", "C:\\Users\\u\\AppData\\Roaming\\npm\\node_modules\\@openai\\codex\\bin\\codex.js"});
        const auto node_snap = aigirl::detect_processes(root);
        expect(node_snap.antigravity_cli, "node.exe running antigravity-cli detected");
        expect(node_snap.codex_cli, "node.exe running @openai/codex detected");

        // Windows language_server_windows_x64 with Antigravity IDE flag
        add("804", "1", "/win/language_server_windows_x64.exe", "language_server_windows_x64",
            {"language_server_windows_x64.exe", "--override_ide_name=antigravity"});
        expect(aigirl::detect_processes(root).antigravity_app, "language_server_windows_x64 detected as antigravity_app");

        // --- macOS .app bundles, Homebrew paths, and macOS terminals ---
        fs::remove_all(root);
        fs::create_directory(root);
        add("900", "1", "/Applications/Antigravity.app/Contents/MacOS/Antigravity", "Antigravity",
            {"/Applications/Antigravity.app/Contents/MacOS/Antigravity"});
        add("901", "900", "/Applications/Antigravity.app/Contents/Frameworks/Antigravity Helper (Renderer).app/Contents/MacOS/Antigravity Helper (Renderer)",
            "Antigravity Helper", {"Antigravity Helper", "--type=renderer"});
        expect(aigirl::detect_processes(root).antigravity_app, "macOS Antigravity.app main process detected");

        fs::remove_all(root);
        fs::create_directory(root);
        add("902", "1", "/Applications/Antigravity.app/Contents/Frameworks/Antigravity Helper (Renderer).app/Contents/MacOS/Antigravity Helper (Renderer)",
            "Antigravity Helper", {"Antigravity Helper", "--type=renderer"});
        expect(!aigirl::detect_processes(root).antigravity_app, "macOS Antigravity renderer helper alone must not trigger");

        add("903", "1", "/Applications/ChatGPT.app/Contents/MacOS/ChatGPT", "ChatGPT",
            {"/Applications/ChatGPT.app/Contents/MacOS/ChatGPT"});
        expect(aigirl::detect_processes(root).codex_app, "macOS ChatGPT.app detected as codex_app");

        fs::remove_all(root);
        fs::create_directory(root);
        add("904", "1", "/Applications/Codex.app/Contents/MacOS/Codex", "Codex",
            {"/Applications/Codex.app/Contents/MacOS/Codex"});
        expect(aigirl::detect_processes(root).codex_app, "macOS Codex.app detected as codex_app");

        fs::remove_all(root);
        fs::create_directory(root);
        add("905", "1", "/Applications/iTerm.app/Contents/MacOS/iTerm2", "iTerm2", {"iTerm2"});
        add("906", "905", "/bin/zsh", "zsh", {"-zsh"});
        add("907", "906", "/opt/homebrew/bin/codex", "codex", {"/opt/homebrew/bin/codex"});
        expect(aigirl::detect_processes(root).codex_cli, "Homebrew arm64 codex CLI detected");
        expect(aigirl::detect_terminal_ai_env(905, root) == aigirl::EnvKind::CODEX_CLI, "macOS iTerm2 child codex detected");

        add("908", "1", "/System/Applications/Utilities/Terminal.app/Contents/MacOS/Terminal", "Terminal", {"Terminal"});
        add("909", "908", "/bin/zsh", "zsh", {"-zsh"});
        add("910", "909", "/usr/local/bin/agy", "agy", {"/usr/local/bin/agy"});
        expect(aigirl::detect_processes(root).antigravity_cli, "Homebrew Intel agy CLI detected");
        expect(aigirl::detect_terminal_ai_env(908, root) == aigirl::EnvKind::ANTIGRAVITY_CLI, "macOS Terminal.app child agy detected");

        add("911", "1", "/Applications/Antigravity.app/Contents/Resources/language_server_macos_arm64",
            "language_server_macos_arm64", {"language_server_macos_arm64", "--override_ide_name=antigravity"});
        expect(aigirl::detect_processes(root).antigravity_app, "language_server_macos_arm64 detected as antigravity_app");

        // --- Claude Code CLI detection (Linux versioned native binary, Windows PS/CMD/conhost/node, probes) ---
        fs::remove_all(root);
        fs::create_directory(root);
        add("1000", "1", "/usr/bin/kitty", "kitty", {"kitty"});
        add("1001", "1000", "/usr/bin/zsh", "zsh", {"zsh"});
        add("1002", "1001", "/home/u/.local/share/claude/versions/2.1.357", "2.1.357", {"claude"});
        expect(aigirl::detect_processes(root).claude_cli, "Linux versioned native Claude Code binary detected");
        expect(aigirl::detect_terminal_ai_env(1000, root) == aigirl::EnvKind::CLAUDE_CLI,
               "terminal child versioned Claude Code binary detected as CLAUDE_CLI");

        // Negative cases: probes, MCP helper, Claude Desktop renderer must NOT trigger claude_cli
        fs::remove_all(root);
        fs::create_directory(root);
        add("1010", "1", "/home/u/.local/share/claude/versions/2.1.357", "claude", {"claude", "--version"});
        add("1011", "1", "/win/claude.exe", "claude", {"claude.exe", "--help"});
        add("1012", "1", "/win/claude.exe", "claude", {"claude.exe", "mcp", "serve"});
        add("1013", "1", "/Applications/Claude.app/Contents/MacOS/Claude", "Claude", {"Claude"});
        add("1014", "1", "/win/claude.exe", "claude", {"claude.exe", "--type=renderer"});
        add("1015", "1", "/win/powershell.exe", "powershell", {"powershell.exe", "-Command", "irm https://claude.ai/install.ps1 | iex"});
        expect(!aigirl::detect_processes(root).claude_cli, "Claude probes, MCP server, Desktop app, and install.ps1 must not trigger claude_cli");

        // Windows PowerShell + conhost + claude.exe + detached WindowsTerminal
        fs::remove_all(root);
        fs::create_directory(root);
        const auto claude_proj = root / "proj_claude";
        const auto win_sys = root / "System32";
        fs::create_directories(claude_proj);
        fs::create_directories(win_sys);
        add("1020", "1", "/win/explorer.exe", "explorer", {"explorer.exe"});
        add("1021", "1020", "/win/powershell.exe", "powershell", {"powershell.exe"});
        add("1022", "1021", "/win/conhost.exe", "conhost", {"conhost.exe"});
        add("1023", "1021", "/win/claude.exe", "claude", {"claude.exe"});
        fs::create_symlink(win_sys, root / "1022" / "cwd");
        fs::create_symlink(claude_proj, root / "1023" / "cwd");
        expect(aigirl::detect_processes(root).claude_cli, "Windows PowerShell child claude.exe detected");
        expect(aigirl::detect_terminal_ai_env(1022, root) == aigirl::EnvKind::CLAUDE_CLI,
               "conhost.exe must climb to parent powershell.exe and find sibling claude.exe");
        expect(aigirl::get_process_cwd(1022, root) == claude_proj.string(),
               "conhost.exe CWD must resolve to claude.exe CWD");
        add("1024", "1", "/win/WindowsTerminal.exe", "WindowsTerminal", {"WindowsTerminal.exe"});
        expect(aigirl::detect_detached_terminal_ai_env("WindowsTerminal", "Windows PowerShell", root) ==
                   aigirl::EnvKind::CLAUDE_CLI,
               "detached WindowsTerminal hosting PowerShell must match running claude.exe");
        expect(aigirl::get_ai_cli_cwd(aigirl::EnvKind::CLAUDE_CLI, root) == claude_proj.string(),
               "get_ai_cli_cwd(CLAUDE_CLI) must return claude.exe CWD");

        // Windows pwsh -File claude.ps1, cmd /c claude.cmd, and npm Node.js claude-code
        fs::remove_all(root);
        fs::create_directory(root);
        add("1030", "1", "/win/pwsh.exe", "pwsh", {"pwsh.exe", "-File", "C:\\Users\\u\\AppData\\Roaming\\npm\\claude.ps1"});
        expect(aigirl::detect_processes(root).claude_cli, "pwsh -File claude.ps1 detected");

        fs::remove_all(root);
        fs::create_directory(root);
        add("1031", "1", "/win/cmd.exe", "cmd", {"cmd.exe", "/c", "claude.cmd"});
        expect(aigirl::detect_processes(root).claude_cli, "cmd /c claude.cmd detected");

        fs::remove_all(root);
        fs::create_directory(root);
        add("1032", "1", "/win/node.exe", "node", {"node.exe", "C:\\Users\\u\\AppData\\Roaming\\npm\\node_modules\\@anthropic-ai\\claude-code\\cli.js"});
        expect(aigirl::detect_processes(root).claude_cli, "node.exe running @anthropic-ai/claude-code detected");

        // DeepSeek Harness Windows desktop, CLI, probes, pwsh, cmd, npx, and node.js detection
        fs::remove_all(root);
        fs::create_directory(root);
        add("1100", "1", "/win/DeepSeek Harness.exe", "DeepSeek Harness", {"DeepSeek Harness.exe", "--type=renderer"});
        add("1101", "1", "/win/dsh.exe", "dsh", {"dsh.exe", "--version"});
        add("1102", "1", "/win/dsh.exe", "dsh", {"dsh.exe", "plugin", "install", "foo"});
        expect(!aigirl::detect_processes(root).deepseek_harness, "DSH helper/probes must not trigger deepseek_harness");

        add("1103", "1", "/win/DeepSeek Harness.exe", "DeepSeek Harness", {"DeepSeek Harness.exe"});
        expect(aigirl::detect_processes(root).deepseek_harness, "DeepSeek Harness.exe detected");

        fs::remove_all(root);
        fs::create_directory(root);
        add("1110", "1", "/win/pwsh.exe", "pwsh", {"pwsh.exe", "-Command", "npx -y @deepseek-ai/dsh web"});
        expect(aigirl::detect_processes(root).deepseek_harness, "pwsh npx @deepseek-ai/dsh detected");

        fs::remove_all(root);
        fs::create_directory(root);
        add("1111", "1", "/win/cmd.exe", "cmd", {"cmd.exe", "/c", "dsh.cmd web"});
        expect(aigirl::detect_processes(root).deepseek_harness, "cmd /c dsh.cmd detected");

        fs::remove_all(root);
        fs::create_directory(root);
        add("1112", "1", "/win/node.exe", "node", {"node.exe", "C:\\Users\\u\\AppData\\Roaming\\npm\\node_modules\\@deepseek-ai\\dsh\\dist\\cli.js"});
        expect(aigirl::detect_processes(root).deepseek_harness, "node.exe running @deepseek-ai/dsh detected");

        fs::remove_all(root);
        std::cout << "Process and terminal-descendant detection checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        fs::remove_all(root);
        std::cerr << e.what() << '\n';
        return 1;
    }
}
