#include "codex_watcher.hpp"
#include "characters/catalog.hpp"

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <unistd.h>
#include <sqlite3.h>

using aigirl::CodexSessionFilter;
using aigirl::CodexWatcher;
using aigirl::EnvKind;
using aigirl::PetState;
using nlohmann::json;
namespace fs = std::filesystem;

static std::string timestamp() {
    auto now = std::time(nullptr);
    char buf[64];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&now));
    return buf;
}

static json record(const std::string& type, json payload) {
    return {{"timestamp", timestamp()}, {"type", type}, {"payload", payload}};
}

static void append(const fs::path& path, const json& value) {
    std::ofstream(path, std::ios::app) << value.dump() << '\n';
}

static void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    char pattern[] = "/tmp/aigirl-codex-XXXXXX";
    const char* dir = mkdtemp(pattern);
    if (!dir) return 1;
    const fs::path root(dir);

    try {
        setenv("CODEX_HOME", dir, 1);
        const auto sprites = root / "sprites";
        setenv("AIGIRL_SPRITES_DIR", sprites.c_str(), 1);
        for (const auto& model : {"5.6-luna", "6-astra", "6.1-sol", "6.1-terra", "6.2-sol"}) {
            fs::create_directories(sprites / model);
            std::ofstream(sprites / model / "idle.png") << "fixture";
        }
        unsetenv("CODEXGIRL_SESSION_FILE");
        unsetenv("AIGIRL_CODEX_SESSION_FILE");

        fs::create_directories(root / "sessions/2026/11/01");
        std::ofstream(root / "config.toml") << "model = 'config-model'\n[profiles.other]\nmodel = 'wrong-model'\n";

        const auto app_path = root / "sessions/2026/11/01/rollout-app.jsonl";
        append(app_path, record("session_meta", {{"id", "t-app"}, {"source", "vscode"}, {"originator", "Codex Desktop"}, {"cwd", "/ws/desktop"}}));
        append(app_path, record("turn_context", {{"model", "gpt-6.2-sol"}}));
        append(app_path, record("event_msg", {{"type", "task_started"}}));

        const auto cli_path = root / "sessions/2026/11/01/rollout-cli.jsonl";
        append(cli_path, record("session_meta", {{"id", "t-cli"}, {"source", "vscode"}, {"originator", "codex-tui"}, {"cwd", "/ws/cli"}}));
        append(cli_path, record("turn_context", {{"model", "gpt-6.1-sol"}}));
        append(cli_path, record("event_msg", {{"type", "task_complete"}}));

        // Helper/subagent rollouts must be ignored.
        const auto subagent = root / "sessions/2026/11/01/rollout-sub.jsonl";
        append(subagent, record("session_meta", {{"source", {{"subagent", "thread_spawn"}}}}));
        const auto helper = root / "sessions/2026/11/01/rollout-helper.jsonl";
        append(helper, record("session_meta", {{"source", "vscode"}, {"originator", "aigirl"}}));

        CodexWatcher app_watcher(CodexSessionFilter::APP_ONLY);
        CodexWatcher cli_watcher(CodexSessionFilter::CLI_ONLY);
        app_watcher.poll();
        cli_watcher.poll();

        expect(app_watcher.session_path() == app_path.string(), "APP_ONLY must select Codex Desktop session");
        expect(app_watcher.raw_model() == "gpt-6.2-sol", "APP_ONLY model");
        expect(app_watcher.activity() == PetState::THINKING, "APP_ONLY active turn");

        expect(cli_watcher.session_path() == cli_path.string(), "CLI_ONLY must select codex-tui session");
        expect(cli_watcher.raw_model() == "gpt-6.1-sol", "CLI_ONLY model");
        expect(cli_watcher.activity() == PetState::IDLE, "CLI_ONLY idle turn");

        // Workspace hint prefers matching session when ANY filter is used.
        CodexWatcher any_watcher(CodexSessionFilter::ANY);
        any_watcher.poll("/ws/cli");
        expect(any_watcher.session_path() == cli_path.string(), "workspace hint selects matching cwd");

        // Rate limits + tools + partial JSON checks on cli_watcher
        const auto reset = static_cast<long long>(std::time(nullptr)) + 3600;
        append(cli_path, record("event_msg", {{"type", "token_count"}, {"rate_limits", {
            {"limit_id", "codex"},
            {"primary", {{"used_percent", 62.0}, {"window_minutes", 300}, {"resets_at", reset}}},
            {"secondary", {{"used_percent", 16.0}, {"window_minutes", 10080}, {"resets_at", reset}}}
        }}}));
        cli_watcher.poll();
        expect(cli_watcher.get_rate_limits()["primary"]["remaining_percent"] == 38.0, "rate limit remaining");

        append(cli_path, record("event_msg", {{"type", "task_started"}}));
        append(cli_path, record("response_item", {{"type", "function_call"}, {"name", "exec_command"}, {"call_id", "r1"}, {"arguments", R"({"cmd":"rg pattern src"})"}}));
        cli_watcher.poll();
        expect(cli_watcher.display_activity() == PetState::READING, "exec_command read classification");

        auto long_record = record("response_item", {{"type", "custom_tool_call"}, {"name", "apply_patch"}, {"call_id", "w1"}, {"input", std::string(70000, 'x')}}).dump();
        { std::ofstream f(cli_path, std::ios::app); f << long_record.substr(0, 30000); }
        cli_watcher.poll();
        { std::ofstream f(cli_path, std::ios::app); f << long_record.substr(30000) << '\n'; }
        cli_watcher.poll();
        expect(cli_watcher.display_activity() == PetState::WORKING, "partial large JSON record survived");

        append(cli_path, record("response_item", {{"type", "message"}, {"role", "user"}, {"content", {{{"type", "input_text"}, {"text", "Пасиба!"}}}}}));
        cli_watcher.poll();
        expect(cli_watcher.display_activity() == PetState::PETTED, "gratitude triggers petted");

        fs::remove_all(root);
        std::cout << "Codex App/CLI watcher checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        fs::remove_all(root);
        std::cerr << e.what() << '\n';
        return 1;
    }
}
