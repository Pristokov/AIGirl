#include "characters/model_registry.hpp"
#include "session_manager.hpp"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sqlite3.h>
#include <stdexcept>
#include <thread>
#include <unistd.h>

using namespace aigirl;
using nlohmann::json;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct TempDirectory {
    fs::path path;
    TempDirectory() {
        char tmpl[] = "/tmp/aigirl-sessions-XXXXXX";
        char* temp = mkdtemp(tmpl);
        if (!temp) throw std::runtime_error("temp directory");
        path = utf8_path(temp);
    }
    ~TempDirectory() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string line(std::string_view type, const json& payload, int second) {
    const auto time = "2026-12-05T00:00:" + std::to_string(second) + ".123Z";
    return json{{"timestamp", time}, {"type", type}, {"payload", payload}}.dump() + "\n";
}

std::string meta(std::string_view id, std::string_view origin, json source = "vscode") {
    return line("session_meta", {{"id", id}, {"originator", origin}, {"source", std::move(source)},
                                 {"cwd", id == "old" ? "/old/project" : "/workspace"}}, 10);
}

std::string start(std::string_view turn, int second) {
    return line("event_msg", {{"type", "task_started"}, {"turn_id", turn}}, second);
}

std::string end(std::string_view turn, int second) {
    return line("event_msg", {{"type", "task_complete"}, {"turn_id", turn}}, second);
}

void append(const fs::path& path, const std::string& data, bool truncate = false) {
    std::ofstream output(path, std::ios::binary | (truncate ? std::ios::trunc : std::ios::app));
    if (!(output << data)) throw std::runtime_error("write fixture");
}

const SessionInfo* session(const SessionInventory& inventory, std::string_view id) {
    for (const auto& entry : inventory.sessions) if (entry.id == id) return &entry;
    return nullptr;
}

std::shared_ptr<const SessionInventory> await(SessionManager& manager, const auto& condition) {
    const auto deadline = std::chrono::steady_clock::now() + 6s;
    do {
        auto value = manager.poll();
        if (value->ready && condition(*value)) return value;
        std::this_thread::sleep_for(40ms);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("timed out waiting for filesystem observation");
}

bool exists_in_state(const SessionInventory& inventory, std::string_view id, TaskState state) {
    const auto* entry = session(inventory, id);
    return entry && entry->state == state;
}

void sql(const fs::path& path, const char* statement) {
    sqlite3* db = nullptr;
    const auto result = sqlite3_open(path_text(path).c_str(), &db);
    if (result == SQLITE_OK && db) sqlite3_busy_timeout(db, 2000);
    const auto status = result == SQLITE_OK ? sqlite3_exec(db, statement, nullptr, nullptr, nullptr) : result;
    sqlite3_close(db);
    if (status != SQLITE_OK) throw std::runtime_error("SQLite fixture statement");
}

} // namespace

int main() {
    try {
        const TempDirectory temp;
        const auto home = temp.path / "codex";
        setenv("CODEX_HOME", path_text(home).c_str(), 1);
        unsetenv("CODEXGIRL_SESSION_FILE");
        unsetenv("AIGIRL_CODEX_SESSION_FILE");
        SessionManager manager(true);
        const auto empty = await(manager, [](const auto&) { return true; });
        require(!select_codex_session(*empty, CodexSessionFilter::ANY), "empty environment has no session");

        const auto day_one = home / "sessions/2026/12/05";
        const auto day_two = home / "sessions/2026/12/06";
        fs::create_directories(day_one);
        fs::create_directories(day_two);
        const auto old = day_one / "rollout-old.jsonl";
        const auto desktop = day_two / "rollout-desktop.jsonl";
        const auto cli = day_two / "rollout-cli.jsonl";
        append(old, meta("old", "Codex Desktop") + start("o1", 11) + end("o1", 12));
        append(desktop, meta("desktop", "Codex Desktop") + start("a1", 13) +
            line("turn_context", {{"turn_id", "a1"}, {"model", "gpt-6.2-sol"}, {"effort", "high"}}, 14));
        append(cli, meta("cli", "codex-tui") + start("c1", 15));
        append(day_two / "rollout-child.jsonl", meta("child", "Codex Desktop",
            {{"subagent", {{"thread_spawn", {{"depth", 1}}}}}}) + start("x1", 16));

        const auto multi = await(manager, [](const auto& view) {
            return view.sessions.size() == 4 && exists_in_state(view, "desktop", TaskState::THINKING) &&
                   exists_in_state(view, "cli", TaskState::THINKING);
        });
        require(select_codex_session(*multi, CodexSessionFilter::ANY)->id == "cli", "latest root turn wins");
        require(select_codex_session(*multi, CodexSessionFilter::APP_ONLY)->id == "desktop", "desktop isolated");
        require(select_codex_session(*multi, CodexSessionFilter::APP_ONLY, "/old/project/subdir")->id == "old",
                "workspace binding retains completed matching session");
        require(select_codex_session(*multi, CodexSessionFilter::ANY, {}, "old")->id == "old", "manual selection");
        require(session(*multi, "desktop")->effort == "high", "active effort from rollout");

        const auto call = line("response_item", {{"type", "function_call"}, {"call_id", "one"},
                                                {"name", "exec"}, {"arguments", "PRIVATE_PROMPT"}}, 17);
        append(desktop, "{malformed\n" + call.substr(0, call.size() - 3));
        const auto partial = await(manager, [](const auto& view) {
            auto* entry = session(view, "desktop");
            return entry && entry->malformed_records == 1;
        });
        require(exists_in_state(*partial, "desktop", TaskState::THINKING), "partial record remains buffered");
        append(desktop, call.substr(call.size() - 3));
        const auto tools = await(manager, [](const auto& view) { return exists_in_state(view, "desktop", TaskState::TOOL_CALL); });
        require(session_diagnostics(*session(*tools, "desktop")).dump().find("PRIVATE_PROMPT") == std::string::npos,
                "tool input excluded from diagnostics");
        require(exists_in_state(*tools, "cli", TaskState::THINKING), "parallel activity is independent");

        append(old, start("o2", 18));
        const auto resumed = await(manager, [](const auto& view) {
            const auto* selected = select_codex_session(view, CodexSessionFilter::APP_ONLY);
            return selected && selected->id == "old" && selected->turn_id == "o2";
        });
        require(exists_in_state(*resumed, "desktop", TaskState::TOOL_CALL), "resuming old file preserves other state");
        {
            SessionManager restarted;
            const auto restored = restarted.poll();
            require(exists_in_state(*restored, "desktop", TaskState::TOOL_CALL), "restart rehydrates pending call");
            require(exists_in_state(*restored, "old", TaskState::THINKING), "silence cannot change a confirmed open turn");
        }

        // Rewrite the same inode to a longer file in one operation.
        append(old, meta("old", "Codex Desktop") + start("o3", 19) + end("o3", 20) +
            line("ignored", {{"extra", std::string(800, 'x')}}, 21), true);
        await(manager, [](const auto& view) {
            const auto* entry = session(view, "old");
            return entry && entry->turn_id == "o3" && entry->state == TaskState::COMPLETED;
        });
        append(desktop, end("a1", 22));
        const auto finished = await(manager, [](const auto& view) {
            return exists_in_state(view, "desktop", TaskState::COMPLETED);
        });
        require(session(*finished, "desktop")->completion_serial == 1, "live completion after resumed observation");

        sql(home / "state_8.sqlite", "CREATE TABLE threads(id TEXT, rollout_path TEXT, model TEXT, "
            "reasoning_effort TEXT, cwd TEXT, originator TEXT, source TEXT, thread_source TEXT, "
            "updated_at_ms INTEGER, archived INTEGER); INSERT INTO threads VALUES"
            "('history-only','', 'future-model','xhigh','/workspace','Codex Desktop','vscode','user',1796428800000,0),"
            "('desktop','', 'stale-model','low','/workspace','Codex Desktop','vscode','user',1796428800000,0)");
        sql(home / "thread_history_2.sqlite", "CREATE TABLE thread_turns(thread_id TEXT, turn_id TEXT, "
            "status TEXT, started_at INTEGER, completed_at INTEGER, rollout_ordinal INTEGER, error_json TEXT);"
            "INSERT INTO thread_turns VALUES ('history-only','h1','failed',1796428800,1796428803,1,'SECRET_ERROR'),"
            "('desktop','a1','completed',1796428800,1796428803,1,NULL)");
        const auto projected = await(manager, [](const auto& view) {
            return exists_in_state(view, "history-only", TaskState::ERROR);
        });
        const auto& history = *session(*projected, "history-only");
        require(!history.has_rollout && history.model == "future-model" && history.effort == "xhigh", "DB-only history");
        require(session(*projected, "desktop")->model == "gpt-6.2-sol", "rollout context wins over SQLite model");
        require(session_diagnostics(history).dump().find("SECRET_ERROR") == std::string::npos, "SQLite error text remains private");

        const auto sprites = temp.path / "sprites";
        fs::create_directories(sprites / "6.1-sol");
        fs::create_directories(sprites / "6.2-sol");
        fs::create_directories(sprites / "6.2-astra");
        fs::create_directories(sprites / "6.3-astra");
        fs::create_directories(sprites / "custom");
        append(sprites / "6.1-sol/idle.png", "fixture");
        append(sprites / "6.2-sol/idle.png", "fixture");
        append(sprites / "6.2-astra/idle.png", "fixture");
        append(sprites / "6.3-astra/idle.png", "fixture");
        append(sprites / "custom/idle.png", "fixture");
        setenv("AIGIRL_SPRITES_DIR", path_text(sprites).c_str(), 1);
        const auto config = temp.path / "models.json";
        append(config, R"({"future-model":{"display_name":"Future","character":"custom"}})");
        ModelRegistry registry(config);
        require(registry.resolve("future-model", EnvKind::CODEX_APP).character == "custom", "config model alias");
        require(registry.resolve("future-model", EnvKind::CODEX_APP).display_name == "Future", "config display name");
        require(registry.resolve("gpt-6.3-astra-wm", EnvKind::CODEX_APP).character == "6.3-astra",
                "GPT Work -wm model resolves to exact character");
        require(registry.resolve("gpt-6.2-sol-wm", EnvKind::CODEX_APP).character == "6.2-sol",
                "GPT Work 6.2-sol-wm resolves cleanly");
        require(registry.resolve("gpt-6-2-thinking", EnvKind::CODEX_APP).character == "6.2-sol",
                "Chat hyphenated thinking slug resolves to 6.2-sol");
        require(registry.resolve("gpt-6-2-pro", EnvKind::CODEX_APP).character == "6.2-astra",
                "Chat 6.2 pro slug resolves to 6.2-astra");
        require(registry.resolve("gpt-6-3-thinking", EnvKind::CODEX_APP).character == "6.3-astra",
                "Chat 6.3 thinking slug resolves to 6.3-astra");
        const auto fallback = registry.resolve("some-other-model", EnvKind::CODEX_CLI);
        require(fallback.character == "6.1-sol" && fallback.display_name == "some-other-model",
                "unknown model uses default sprites with original ID");

        // Codex App Chat & GPT Work mode tracking via .codex-global-state.sqlite and sqlite/codex.db.
        fs::create_directories(home / "sqlite");
        const auto gs_db = home / ".codex-global-state.sqlite";
        const auto cat_db = home / "sqlite" / "codex.db";
        const auto now_ms = static_cast<long long>(epoch_now() * 1000.0);
        const auto now_sec = static_cast<long long>(epoch_now());

        sql(gs_db,
            "CREATE TABLE settings(scope TEXT, key TEXT, value TEXT);"
            "INSERT INTO settings VALUES"
            "('electron-owner-atoms:test','desktop-last-route-v1','{\"route\":\"/c/chat-1\",\"row\":{}}'),"
            "('electron-owner-atoms:test','home-composer-mode-v1','\"chat\"'),"
            "('electron-owner-atoms:test','chatgpt-last-selected-model-v1',"
            " '{\"slug\":\"gpt-6-2-thinking\",\"thinkingEffort\":\"extended\",\"versionId\":\"latest\"}'),"
            "('electron-owner-atoms:test','chatgpt-work-model-settings-v1',"
            " '{\"modelSettings\":{\"defaultModelSlug\":null,\"lastUsedModelSlug\":\"gpt-6.3-astra-wm\"},"
            "  \"thinkingEffort\":\"extended\",\"versionId\":\"6.3 Astra\"}');");
        sql(cat_db, (
            "CREATE TABLE local_thread_catalog("
            "host_id TEXT, thread_id TEXT, display_title TEXT, source_created_at REAL, source_updated_at REAL,"
            "source_recency_at REAL, source_kind TEXT, conversation_origin TEXT, chatgpt_async_status INTEGER,"
            "missing_candidate INTEGER);"
            "CREATE TABLE active_chat_turns("
            "profile TEXT, account_id TEXT, user_id TEXT, thread_id TEXT, launch_id TEXT, observed_at_ms INTEGER);"
            "INSERT INTO local_thread_catalog VALUES"
            "('chatgpt:acc','chat-1','SECRET_CHAT_TITLE'," + std::to_string(now_sec - 60) + "," +
            std::to_string(now_sec - 10) + "," + std::to_string(now_sec - 10) + ",'chatgpt',NULL,NULL,0),"
            "('chatgpt:acc','work-1','SECRET_WORK_TITLE'," + std::to_string(now_sec - 50) + "," +
            std::to_string(now_sec - 5) + "," + std::to_string(now_sec - 5) + ",'chatgpt','tpp',NULL,0);").c_str());

        const auto chat_idle = await(manager, [](const auto& view) {
            const auto* selected = select_codex_session(view, CodexSessionFilter::APP_ONLY);
            return selected && selected->id == "chat-1" && selected->mode == "chat" &&
                   selected->model == "gpt-6-2-thinking" && selected->state == TaskState::IDLE;
        });
        require(chat_idle->desktop_mode == "chat", "desktop_mode tracks chat route");
        require(session_diagnostics(*session(*chat_idle, "chat-1")).dump().find("SECRET_CHAT_TITLE") == std::string::npos,
                "chat titles stay out of diagnostics");

        // Live active turn in Chat (thinking model -> THINKING).
        sql(cat_db, (
            "INSERT INTO active_chat_turns VALUES('p','a','u','chat-1','l1'," +
            std::to_string(now_ms) + ");").c_str());
        const auto chat_active = await(manager, [](const auto& view) {
            const auto* selected = select_codex_session(view, CodexSessionFilter::APP_ONLY);
            return selected && selected->id == "chat-1" && selected->state == TaskState::THINKING &&
                   selected->sprite == PetState::THINKING;
        });
        require(chat_active->desktop_mode == "chat", "active chat turn preserves chat mode");

        // Turn completes when removed from active_chat_turns.
        sql(cat_db, "DELETE FROM active_chat_turns;");
        const auto chat_done = await(manager, [](const auto& view) {
            const auto* entry = session(view, "chat-1");
            return entry && entry->state == TaskState::COMPLETED && entry->completion_serial == 1;
        });
        require(select_codex_session(*chat_done, CodexSessionFilter::APP_ONLY)->id == "chat-1",
                "completed routed chat remains selected");

        // Switch route to GPT Work (/c/work-1 with conversation_origin='tpp') and start work turn.
        sql(gs_db,
            "UPDATE settings SET value='{\"route\":\"/c/work-1\",\"row\":{}}' WHERE key='desktop-last-route-v1';");
        sql(cat_db, (
            "INSERT INTO active_chat_turns VALUES('p','a','u','work-1','l1'," +
            std::to_string(now_ms + 500) + ");").c_str());
        const auto work_active = await(manager, [](const auto& view) {
            const auto* selected = select_codex_session(view, CodexSessionFilter::APP_ONLY);
            return selected && selected->id == "work-1" && selected->mode == "work" &&
                   selected->model == "gpt-6.3-astra-wm" && selected->state == TaskState::WORKING &&
                   selected->sprite == PetState::WORKING;
        });
        require(work_active->desktop_mode == "work", "desktop_mode tracks GPT Work route");

        // Finish GPT Work turn and switch back to local Code thread.
        sql(cat_db, "DELETE FROM active_chat_turns;");
        sql(gs_db,
            "UPDATE settings SET value='{\"route\":\"/local/desktop\",\"row\":{}}' WHERE key='desktop-last-route-v1';");
        const auto back_to_code = await(manager, [](const auto& view) {
            const auto* selected = select_codex_session(view, CodexSessionFilter::APP_ONLY);
            return selected && selected->id == "desktop" && selected->mode == "code" &&
                   view.desktop_mode == "code";
        });
        require(session(*back_to_code, "work-1")->completion_serial == 1,
                "GPT Work turn completion recorded");

        // Home composer in GPT Work mode.
        sql(gs_db,
            "UPDATE settings SET value='{\"route\":\"/\",\"row\":{\"sidebarArea\":\"home\"}}' "
            "WHERE key='desktop-last-route-v1';"
            "UPDATE settings SET value='\"work\"' WHERE key='home-composer-mode-v1';");
        const auto home_work = await(manager, [](const auto& view) {
            const auto* selected = select_codex_session(view, CodexSessionFilter::APP_ONLY);
            return selected && selected->id == "codex-app:work" && selected->mode == "work" &&
                   selected->model == "gpt-6.3-astra-wm" && view.desktop_mode == "work";
        });
        require(home_work->active_desktop_session_id == "codex-app:work", "home composer work route selected");

        // Regression: an abandoned/stale TOOL_CALL 6.1-sol rollout must NOT hijack an idle routed 6.3-astra thread.
        const auto stale_sol = home / "sessions/2026/12/01/rollout-stale-sol.jsonl";
        fs::create_directories(stale_sol.parent_path());
        append(stale_sol,
            line("session_meta", {{"id", "stale-sol"}, {"originator", "Codex Desktop"}, {"source", "vscode"}, {"cwd", "/workspace"}}, 10) +
            line("turn_context", {{"turn_id", "s1"}, {"model", "gpt-6.1-sol"}}, 11) +
            line("event_msg", {{"type", "task_started"}, {"turn_id", "s1"}}, 12) +
            line("response_item", {{"type", "function_call"}, {"call_id", "sc1"}, {"name", "exec"}, {"arguments", "x"}}, 13));
        sql(gs_db,
            "UPDATE settings SET value='{\"route\":\"/local/desktop\",\"row\":{}}' WHERE key='desktop-last-route-v1';");
        sql(home / "state_8.sqlite",
            ("UPDATE threads SET model='gpt-6.3-astra', updated_at_ms=" + std::to_string(now_ms) + " WHERE id='desktop';").c_str());
        sql(home / "thread_history_2.sqlite",
            ("INSERT INTO thread_turns VALUES ('desktop','a2','completed'," +
            std::to_string(now_sec - 20) + "," + std::to_string(now_sec - 10) + ",2,NULL);").c_str());
        const auto route_wins = await(manager, [](const auto& view) {
            const auto* selected = select_codex_session(view, CodexSessionFilter::APP_ONLY);
            return selected && selected->id == "desktop" && selected->state == TaskState::COMPLETED;
        });
        require(select_codex_session(*route_wins, CodexSessionFilter::APP_ONLY)->id == "desktop",
                "routed idle desktop thread beats stale active rollout");

        // Codex CLI 0.180.0 live model switching via log/tui/*.log and config.toml
        // (including when a resumed thread is a legacy helper/vscode session).
        const auto legacy_helper = home / "sessions/2026/11/25/rollout-legacy-helper.jsonl";
        fs::create_directories(legacy_helper.parent_path());
        append(legacy_helper,
            line("session_meta", {{"id", "legacy-helper"}, {"originator", "codexgirl"}, {"source", "vscode"}, {"cwd", "/workspace"}}, 10) +
            line("event_msg", {{"type", "thread_settings_applied"}, {"thread_settings", {{"model", "gpt-6.3-astra"}, {"reasoning_effort", "low"}}}}, 11));

        const auto tui_dir = home / "log/tui";
        fs::create_directories(tui_dir);
        const auto tui_log = tui_dir / "session-1.log";
        append(tui_log,
            "2026-12-24T12:05:14.383881Z  INFO Selected model: gpt-6-astra, Selected effort: low\n"
            "2026-12-24T12:05:49.728746Z  INFO Selected model: gpt-6.3-astra, Selected effort: medium\n");
        const auto cli_tui = await(manager, [](const auto& view) {
            const auto* selected = select_codex_session(view, CodexSessionFilter::CLI_ONLY, "/workspace");
            return selected && selected->id == "codex-cli:selection" &&
                   selected->model == "gpt-6.3-astra" && selected->effort == "medium" &&
                   selected->last_event == "codex_cli.tui_log";
        });
        require(select_codex_session(*cli_tui, CodexSessionFilter::APP_ONLY)->id == "desktop",
                "CLI TUI log selection does not leak into APP_ONLY");

        // Live TUI model switch updates immediately without any new rollout.
        append(tui_log,
            "2026-12-24T12:06:10.100000Z  INFO Selected model: gpt-6.2-astra, Selected effort: high\n");
        await(manager, [](const auto& view) {
            const auto* selected = select_codex_session(view, CodexSessionFilter::CLI_ONLY, "/workspace");
            return selected && selected->id == "codex-cli:selection" &&
                   selected->model == "gpt-6.2-astra" && selected->effort == "high";
        });

        // A live config.toml change (ignoring [profiles.*]) works as fallback when newer than TUI log.
        std::this_thread::sleep_for(600ms);
        append(home / "config.toml",
            "model = \"gpt-6.1-sol\"\n"
            "model_reasoning_effort = \"xhigh\"\n"
            "[profiles.other]\n"
            "model = \"wrong-profile-model\"\n", true);
        await(manager, [](const auto& view) {
            const auto* selected = select_codex_session(view, CodexSessionFilter::CLI_ONLY, "/workspace");
            return selected && selected->id == "codex-cli:selection" &&
                   selected->model == "gpt-6.1-sol" && selected->effort == "xhigh" &&
                   selected->last_event == "codex_cli.config";
        });

        // A newer real codex-cli rollout turn_context takes priority over older TUI/config selection.
        const auto fresh_ts = static_cast<long long>(epoch_now()) + 10;
        std::tm tm_buf{};
        const time_t fresh_time = static_cast<time_t>(fresh_ts);
        gmtime_r(&fresh_time, &tm_buf);
        char iso[64];
        std::strftime(iso, sizeof(iso), "%Y-%m-%dT%H:%M:%SZ", &tm_buf);
        const auto cli_fresh = day_two / "rollout-cli-fresh.jsonl";
        append(cli_fresh,
            json{{"timestamp", iso}, {"type", "session_meta"}, {"payload", {
                {"id", "cli-fresh"}, {"originator", "codex-tui"}, {"source", "cli"}, {"cwd", "/workspace"}
            }}}.dump() + "\n" +
            json{{"timestamp", iso}, {"type", "turn_context"}, {"payload", {
                {"turn_id", "cf1"}, {"model", "gpt-6.2-sol"}, {"effort", "low"}
            }}}.dump() + "\n" +
            json{{"timestamp", iso}, {"type", "event_msg"}, {"payload", {
                {"type", "task_complete"}, {"turn_id", "cf1"}
            }}}.dump() + "\n");
        await(manager, [](const auto& view) {
            const auto* selected = select_codex_session(view, CodexSessionFilter::CLI_ONLY, "/workspace");
            return selected && selected->id == "cli-fresh" && selected->model == "gpt-6.2-sol";
        });

        std::cout << "Filesystem watch, parallel sessions, SQLite history, Chat/GPT Work, CLI TUI/config and model registry checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
