#include "antigravity_watcher.hpp"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <unistd.h>
#include <sqlite3.h>
#include <nlohmann/json.hpp>

using aigirl::AntigravityWatcher;
using aigirl::EnvKind;
using aigirl::PetState;
using nlohmann::json;
namespace fs = std::filesystem;

static std::string iso_now() {
    auto now = std::time(nullptr);
    char buf[64];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&now));
    return buf;
}

static void append_step(const fs::path& p, const json& obj) {
    std::ofstream(p, std::ios::app) << obj.dump() << '\n';
}

static void expect(bool cond, const char* msg) {
    if (!cond) throw std::runtime_error(msg);
}

int main() {
    char pattern[] = "/tmp/aigirl-agy-XXXXXX";
    char* dir = mkdtemp(pattern);
    if (!dir) return 1;
    const fs::path root(dir);

    try {
        const fs::path ide_home = root / "ide";
        const fs::path cli_home = root / "cli";
        const fs::path ide_logs = root / "ide_logs";
        fs::create_directories(ide_home / "brain/conv-a/.system_generated/logs");
        fs::create_directories(ide_home / "brain/conv-b/.system_generated/logs");
        fs::create_directories(ide_home / "brain/conv-cli-sync/.system_generated/logs");
        fs::create_directories(cli_home / "brain/conv-cli/.system_generated/logs");
        fs::create_directories(cli_home / "log");
        fs::create_directories(ide_logs);

        setenv("AIGIRL_AGY_APP_HOME", ide_home.c_str(), 1);
        setenv("AIGIRL_AGY_CLI_HOME", cli_home.c_str(), 1);
        setenv("AIGIRL_AGY_IDE_LOGS", ide_logs.c_str(), 1);
        unsetenv("AIGIRL_AGY_APP_TRANSCRIPT");
        unsetenv("AIGIRL_AGY_CLI_TRANSCRIPT");

        sqlite3* db = nullptr;
        expect(sqlite3_open((ide_home / "conversation_summaries.db").c_str(), &db) == SQLITE_OK, "open summaries db");
        expect(sqlite3_exec(db, "CREATE TABLE conversation_summaries (conversation_id TEXT PRIMARY KEY, workspace_uris TEXT, status TEXT, source TEXT)", nullptr, nullptr, nullptr) == SQLITE_OK, "create summaries table");
        expect(sqlite3_exec(db,
            "INSERT INTO conversation_summaries VALUES "
            "('conv-a', '[\"file:///ws/project-a\"]', 'CASCADE_RUN_STATUS_IDLE', ''),"
            "('conv-b', '[\"file:///ws/project-b\"]', 'CASCADE_RUN_STATUS_IDLE', ''),"
            "('conv-cli-sync', '[\"file:///ws/project-a\"]', 'CASCADE_RUN_STATUS_RUNNING', 'CORTEX_TRAJECTORY_SOURCE_CLI')",
            nullptr, nullptr, nullptr) == SQLITE_OK, "insert summaries");

        const auto tx_a = ide_home / "brain/conv-a/.system_generated/logs/transcript.jsonl";
        const auto tx_b = ide_home / "brain/conv-b/.system_generated/logs/transcript.jsonl";
        const auto tx_sync = ide_home / "brain/conv-cli-sync/.system_generated/logs/transcript.jsonl";

        append_step(tx_a, {{"step_index", 0}, {"source", "USER_EXPLICIT"}, {"type", "USER_INPUT"}, {"status", "DONE"}, {"created_at", iso_now()}, {"content", "<USER_REQUEST>\nhi\n</USER_REQUEST>"}});
        append_step(tx_a, {{"step_index", 1}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"}, {"created_at", iso_now()}, {"model", "gemini-4-hydrogen-xhigh"}});
        append_step(tx_b, {{"step_index", 0}, {"source", "USER_EXPLICIT"}, {"type", "USER_INPUT"}, {"status", "DONE"}, {"created_at", iso_now()}, {"content", "<USER_REQUEST>\nhi\n</USER_REQUEST>"}});
        append_step(tx_b, {{"step_index", 1}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"}, {"created_at", iso_now()}, {"model", "gemini-4-hydrogen-low"}});
        append_step(tx_sync, {{"step_index", 0}, {"source", "USER_EXPLICIT"}, {"type", "USER_INPUT"}, {"status", "DONE"}, {"created_at", iso_now()}, {"content", "<USER_REQUEST>\nhi\n</USER_REQUEST>"}});
        fs::last_write_time(tx_sync, fs::file_time_type::clock::now() + std::chrono::seconds(5));

        AntigravityWatcher ide_watcher(EnvKind::ANTIGRAVITY_APP);
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.conversation_id() == "conv-a", "workspace filter must select conv-a and skip CLI-synced conv");
        expect(ide_watcher.raw_model() == "gemini-4-hydrogen-xhigh", "IDE transcript model read");
        expect(ide_watcher.activity() == PetState::IDLE, "completed turn is idle");
        expect(ide_watcher.session().completion_serial == 0, "replayed response does not trigger completion");

        append_step(tx_a, {{"step_index", 2}, {"source", "USER_EXPLICIT"}, {"type", "USER_INPUT"}, {"status", "DONE"}, {"created_at", iso_now()}, {"content", "<USER_REQUEST>\ncheck files\n</USER_REQUEST>\n<USER_SETTINGS_CHANGE>The user changed setting `Model Selection` from None to Gemini 4 Hydrogen (High).</USER_SETTINGS_CHANGE>"}});
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.raw_model() == "Gemini 4 Hydrogen (High)", "settings change marker updates model");
        expect(ide_watcher.activity() == PetState::THINKING, "user input starts thinking");

        append_step(tx_a, {{"step_index", 3}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"}, {"created_at", iso_now()}, {"model", "gemini-4-hydrogen-xhigh"}, {"tool_calls", {{{"name", "read_file"}}}}});
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.raw_model() == "gemini-4-hydrogen-xhigh", "planner model overrides settings");
        expect(ide_watcher.display_activity() == PetState::READING, "read_file shows reading");

        append_step(tx_a, {{"step_index", 4}, {"source", "MODEL"}, {"type", "GENERIC"}, {"status", "DONE"}, {"created_at", iso_now()}, {"content", "ok"}});
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.display_activity() == PetState::READING, "fast tool visible briefly after completion");
        std::this_thread::sleep_for(std::chrono::milliseconds(1250));
        expect(ide_watcher.display_activity() == PetState::THINKING, "returns to thinking after tool window");

        append_step(tx_a, {{"step_index", 5}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"}, {"created_at", iso_now()}, {"tool_calls", {{{"name", "edit_file"}}}}});
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.display_activity() == PetState::WORKING, "edit_file shows working");

        append_step(tx_a, {{"step_index", 6}, {"source", "MODEL"}, {"type", "GENERIC"}, {"status", "DONE"}, {"created_at", iso_now()}, {"content", "ok"}});
        append_step(tx_a, {{"step_index", 7}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"}, {"created_at", iso_now()}, {"tool_calls", {{{"name", "ask_question"}}}}});
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.display_activity() == PetState::NOTIFY, "ask_question shows notify");

        append_step(tx_a, {{"step_index", 8}, {"source", "MODEL"}, {"type", "GENERIC"}, {"status", "DONE"}, {"created_at", iso_now()}, {"content", "answered"}});
        append_step(tx_a, {{"step_index", 9}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"}, {"created_at", iso_now()}});
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.activity() == PetState::IDLE, "final response returns to idle");
        expect(ide_watcher.session().state == aigirl::TaskState::COMPLETED &&
               ide_watcher.session().completion_serial == 1, "live final response marks task complete once");
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.session().completion_serial == 1, "polling does not repeat completion");

        append_step(tx_a, {{"step_index", 10}, {"source", "USER_EXPLICIT"}, {"type", "USER_INPUT"}, {"status", "DONE"}, {"created_at", iso_now()}, {"content", "<USER_REQUEST>\nСпасибо!\n</USER_REQUEST>"}});
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.display_activity() == PetState::PETTED, "gratitude triggers petted");

        // CLI watcher checks: settings.json + cli.log confirmation
        std::ofstream(cli_home / "settings.json") << R"JSON({"model":"Gemini 4 Hydrogen (Medium)"})JSON";
        const auto cli_tx = cli_home / "brain/conv-cli/.system_generated/logs/transcript.jsonl";
        append_step(cli_tx, {{"step_index", 0}, {"source", "USER_EXPLICIT"}, {"type", "USER_INPUT"}, {"status", "DONE"}, {"created_at", iso_now()}, {"content", "<USER_REQUEST>\nrun\n</USER_REQUEST>"}});
        const auto cli_log = cli_home / "log/cli-20261201_000000.log";
        {
            std::ofstream lf(cli_log, std::ios::app);
            lf << "I1201 00:00:01 model_config_manager.go:375] label=\"Gemini 4 Hydrogen (XHigh)\"\n";
            lf << "I1201 00:00:02 Surfacing tool confirmation: \"run_command\" at step 4\n";
        }
        AntigravityWatcher cli_watcher(EnvKind::ANTIGRAVITY_CLI);
        cli_watcher.poll();
        expect(cli_watcher.raw_model() == "Gemini 4 Hydrogen (XHigh)", "cli log label updates model");
        expect(cli_watcher.activity() == PetState::NOTIFY, "cli confirmation triggers notify");

        {
            std::ofstream lf(cli_log, std::ios::app);
            lf << "I1201 00:00:03 Responding to tool confirmation: approved=true stepIdx=4\n";
        }
        cli_watcher.poll();
        expect(cli_watcher.activity() == PetState::THINKING, "confirmation response restores thinking");
        append_step(cli_tx, {{"step_index", 1}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "CANCELLED"}});
        cli_watcher.poll();
        expect(cli_watcher.session().completion_serial == 0, "cancelled task does not complete");

        // Regression: null / mistyped fields in transcript.jsonl must not throw uncaught nlohmann::json::type_error
        append_step(cli_tx, {{"step_index", nullptr}, {"source", 123}, {"type", "USER_INPUT"}, {"status", nullptr},
                             {"created_at", nullptr}, {"content", {{"text", "multipart"}}}});
        append_step(cli_tx, {{"step_index", 2}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"},
                             {"created_at", iso_now()}, {"tool_calls", {{{"name", nullptr}}}}});
        cli_watcher.poll();
        expect(cli_watcher.activity() == PetState::IDLE, "null/mistyped transcript fields must not crash or get stuck");

        // Antigravity App UI bar selection via antigravity_state.pbtxt (known placeholder + DB-learned placeholder)
        fs::create_directories(ide_home / "conversations");
        {
            sqlite3* cdb = nullptr;
            expect(sqlite3_open((ide_home / "conversations/conv-a.db").c_str(), &cdb) == SQLITE_OK, "open conv db");
            expect(sqlite3_exec(cdb, "CREATE TABLE gen_metadata (idx INTEGER PRIMARY KEY, data BLOB, size INTEGER)", nullptr, nullptr, nullptr) == SQLITE_OK, "create gen_metadata");
            std::string blob("hdr ");
            blob.append("\x0a\x0amodel_enum\x12", 13);
            const std::string ph = "MODEL_PLACEHOLDER_M999";
            blob.push_back(static_cast<char>(ph.size()));
            blob += ph;
            blob += " Claude Sonnet 5.5 (High) tail";
            sqlite3_stmt* ins = nullptr;
            expect(sqlite3_prepare_v2(cdb, "INSERT INTO gen_metadata VALUES (1, ?, ?)", -1, &ins, nullptr) == SQLITE_OK, "prep gen_metadata");
            sqlite3_bind_blob(ins, 1, blob.data(), static_cast<int>(blob.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int(ins, 2, static_cast<int>(blob.size()));
            expect(sqlite3_step(ins) == SQLITE_DONE, "insert gen_metadata");
            sqlite3_finalize(ins);

            std::string helium_blob("hdr ");
            helium_blob.append("\x0a\x0amodel_enum\x12", 13);
            const std::string helium_ph = "MODEL_PLACEHOLDER_M998";
            helium_blob.push_back(static_cast<char>(helium_ph.size()));
            helium_blob += helium_ph;
            helium_blob += " Gemini Helium (Medium) tail";
            sqlite3_stmt* ins2 = nullptr;
            expect(sqlite3_prepare_v2(cdb, "INSERT INTO gen_metadata VALUES (2, ?, ?)", -1, &ins2, nullptr) == SQLITE_OK, "prep helium gen_metadata");
            sqlite3_bind_blob(ins2, 1, helium_blob.data(), static_cast<int>(helium_blob.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int(ins2, 2, static_cast<int>(helium_blob.size()));
            expect(sqlite3_step(ins2) == SQLITE_DONE, "insert helium gen_metadata");
            sqlite3_finalize(ins2);
            sqlite3_close(cdb);
        }
        const auto state_pbtxt = ide_home / "antigravity_state.pbtxt";
        {
            std::ofstream sf(state_pbtxt, std::ios::trunc);
            sf << "last_selected_agent_model:  MODEL_PLACEHOLDER_M402\n";
        }
        fs::last_write_time(state_pbtxt, fs::file_time_type::clock::now() + std::chrono::seconds(10));
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.raw_model() == "claude-opus-5-5-high", "bar selection M402 must switch to Opus 5.5 immediately");
        {
            std::ofstream sf(state_pbtxt, std::ios::trunc);
            sf << "last_selected_agent_model:  MODEL_PLACEHOLDER_M437\n";
        }
        fs::last_write_time(state_pbtxt, fs::file_time_type::clock::now() + std::chrono::seconds(11));
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.raw_model() == "gemini-4-carbon-medium", "bar selection M437 must switch to 4 Carbon immediately");
        {
            std::ofstream sf(state_pbtxt, std::ios::trunc);
            sf << "last_selected_agent_model:  MODEL_PLACEHOLDER_M404\n";
        }
        fs::last_write_time(state_pbtxt, fs::file_time_type::clock::now() + std::chrono::seconds(12));
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.raw_model() == "claude-sonnet-5-5-medium", "bar selection M404 must switch to Sonnet 5.5 immediately");
        {
            std::ofstream sf(state_pbtxt, std::ios::trunc);
            sf << "last_selected_agent_model:  MODEL_PLACEHOLDER_M999\n";
        }
        fs::last_write_time(state_pbtxt, fs::file_time_type::clock::now() + std::chrono::seconds(13));
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.raw_model() == "Claude Sonnet 5.5 (High)", "bar selection must resolve DB-learned placeholder to Sonnet 5.5 immediately");
        {
            std::ofstream sf(state_pbtxt, std::ios::trunc);
            sf << "last_selected_agent_model:  MODEL_PLACEHOLDER_M556\n";
        }
        fs::last_write_time(state_pbtxt, fs::file_time_type::clock::now() + std::chrono::seconds(14));
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.raw_model() == "gemini-4-helium-high", "bar selection M556 must switch to 4 Helium immediately");
        {
            std::ofstream sf(state_pbtxt, std::ios::trunc);
            sf << "last_selected_agent_model:  MODEL_PLACEHOLDER_M557\n";
        }
        fs::last_write_time(state_pbtxt, fs::file_time_type::clock::now() + std::chrono::seconds(15));
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.raw_model() == "gemini-4-helium-medium", "bar selection M557 must switch to 4 Helium Medium immediately");
        {
            std::ofstream sf(state_pbtxt, std::ios::trunc);
            sf << "last_selected_agent_model:  MODEL_PLACEHOLDER_M558\n";
        }
        fs::last_write_time(state_pbtxt, fs::file_time_type::clock::now() + std::chrono::seconds(16));
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.raw_model() == "gemini-4-helium-low", "bar selection M558 must switch to 4 Helium Low immediately");
        {
            std::ofstream sf(state_pbtxt, std::ios::trunc);
            sf << "last_selected_agent_model:  MODEL_PLACEHOLDER_M559\n";
        }
        fs::last_write_time(state_pbtxt, fs::file_time_type::clock::now() + std::chrono::seconds(17));
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.raw_model() == "gemini-4-helium-xhigh", "bar selection M559 must switch to 4 Helium XHigh immediately");
        {
            std::ofstream sf(state_pbtxt, std::ios::trunc);
            sf << "last_selected_agent_model:  MODEL_PLACEHOLDER_M998\n";
        }
        fs::last_write_time(state_pbtxt, fs::file_time_type::clock::now() + std::chrono::seconds(18));
        ide_watcher.poll("/ws/project-a");
        expect(ide_watcher.raw_model() == "Gemini Helium (Medium)", "bar selection must resolve DB-learned versionless Gemini Helium label");

        // Regression: switching between Antigravity chats (via window title or annotations last_user_view_time)
        // must immediately switch conversation_id and raw_model to the opened chat's model without overwriting it
        // with stale antigravity_state.pbtxt.
        expect(sqlite3_exec(db, "ALTER TABLE conversation_summaries ADD COLUMN title TEXT DEFAULT ''", nullptr, nullptr, nullptr) == SQLITE_OK, "add title col");
        expect(sqlite3_exec(db, "ALTER TABLE conversation_summaries ADD COLUMN preview TEXT DEFAULT ''", nullptr, nullptr, nullptr) == SQLITE_OK, "add preview col");
        expect(sqlite3_exec(db,
            "UPDATE conversation_summaries SET title='', preview='Neon chat about architecture refactor' WHERE conversation_id='conv-a';"
            "UPDATE conversation_summaries SET title='Waybar Icon Command Customization', preview='Waybar Icon Command Customization' WHERE conversation_id='conv-b';",
            nullptr, nullptr, nullptr) == SQLITE_OK, "update titles");
        append_step(tx_a, {{"step_index", 11}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"},
                           {"created_at", iso_now()}, {"model", "gemini-4-neon-high"}});
        // Make conv-b older on disk than conv-a, give conv-b Hydrogen model, and backdate state_pbtxt so it is stale
        append_step(tx_b, {{"step_index", 2}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"},
                           {"created_at", iso_now()}, {"model", "gemini-4-hydrogen-xhigh"}});
        fs::last_write_time(state_pbtxt, fs::file_time_type::clock::now() - std::chrono::hours(48));
        fs::last_write_time(tx_b, fs::file_time_type::clock::now() - std::chrono::hours(24));
        fs::last_write_time(tx_a, fs::file_time_type::clock::now());

        // Switching via truncated window title immediately switches to conv-b (Hydrogen)
        ide_watcher.poll("", "Waybar Icon Command Custo...");
        expect(ide_watcher.conversation_id() == "conv-b", "window title hint must immediately switch to conv-b");
        expect(ide_watcher.raw_model() == "gemini-4-hydrogen-xhigh", "switching to conv-b must switch model to Hydrogen");

        // Workspace-suffixed truncated window title ("<Title> - AI...") must still match conv-b
        ide_watcher.poll("", "Neon chat about archit...");
        expect(ide_watcher.conversation_id() == "conv-a", "window title preview prefix must switch back to conv-a");
        expect(ide_watcher.raw_model() == "gemini-4-neon-high", "switching back to conv-a must restore Neon");
        ide_watcher.poll("", "Waybar Icon Command Customization - AI...");
        expect(ide_watcher.conversation_id() == "conv-b", "workspace-suffixed truncated window title must match conv-b");
        expect(ide_watcher.raw_model() == "gemini-4-hydrogen-xhigh", "workspace-suffixed switch must adopt conv-b Hydrogen model");
        ide_watcher.poll("", "Neon chat about archit...");
        expect(ide_watcher.conversation_id() == "conv-a", "switch back to conv-a");

        // Regression: losing window title (e.g. Antigravity window closing) must NOT immediately
        // force re-discovery and flip to a different conversation/model on that tick.
        fs::create_directories(ide_home / "annotations");
        const long long future_sec = static_cast<long long>(std::time(nullptr)) + 120;
        {
            std::ofstream af(ide_home / "annotations/conv-b.pbtxt", std::ios::trunc);
            af << "title:\"Waybar Icon Command Customization\" last_user_view_time:{seconds:" << future_sec << " nanos:500000000}\n";
        }
        ide_watcher.poll("", "");
        expect(ide_watcher.conversation_id() == "conv-a", "empty window title must not immediately hijack active chat");
        expect(ide_watcher.raw_model() == "gemini-4-neon-high", "empty window title must not immediately switch model");

        // Switching without window title via annotations/<cid>.pbtxt last_user_view_time once discovery interval elapses
        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        ide_watcher.poll("", "");
        expect(ide_watcher.conversation_id() == "conv-b", "annotations last_user_view_time must switch to conv-b without window title");
        expect(ide_watcher.raw_model() == "gemini-4-hydrogen-xhigh", "annotation switch must adopt conv-b Hydrogen model");

        // Regression: subagent conversations (parent_conversation_id / nesting_depth > 0) must be ignored.
        fs::create_directories(ide_home / "brain/conv-sub/.system_generated/logs");
        const auto tx_sub = ide_home / "brain/conv-sub/.system_generated/logs/transcript.jsonl";
        append_step(tx_sub, {{"step_index", 0}, {"source", "USER_EXPLICIT"}, {"type", "USER_INPUT"}, {"status", "DONE"}, {"created_at", iso_now()}, {"content", "<USER_REQUEST>\nsub\n</USER_REQUEST>"}});
        fs::last_write_time(tx_sub, fs::file_time_type::clock::now() + std::chrono::hours(1));
        expect(sqlite3_exec(db, "ALTER TABLE conversation_summaries ADD COLUMN parent_conversation_id TEXT DEFAULT ''", nullptr, nullptr, nullptr) == SQLITE_OK, "add parent col");
        expect(sqlite3_exec(db, "ALTER TABLE conversation_summaries ADD COLUMN nesting_depth INTEGER DEFAULT 0", nullptr, nullptr, nullptr) == SQLITE_OK, "add nesting col");
        expect(sqlite3_exec(db, "INSERT INTO conversation_summaries (conversation_id, workspace_uris, status, source, parent_conversation_id, nesting_depth) VALUES ('conv-sub', '[\"file:///ws/project-a\"]', 'CASCADE_RUN_STATUS_RUNNING', '', 'conv-a', 1)", nullptr, nullptr, nullptr) == SQLITE_OK, "insert subagent");
        {
            std::ofstream af(ide_home / "annotations/conv-sub.pbtxt", std::ios::trunc);
            af << "last_user_view_time:{seconds:" << (future_sec + 300) << " nanos:0}\n";
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        ide_watcher.poll("", "");
        expect(ide_watcher.conversation_id() == "conv-b", "subagent conversation must never be selected as active chat");

        // Regression: when antigravity_state.pbtxt is NEWER than an older chat's transcript (e.g. user changed
        // dropdown to Opus 5.5 without sending a message), switching to that older chat must show Opus 5.5
        // instead of falling back to stale Helium/Hydrogen from its old transcript.
        {
            std::ofstream sf(state_pbtxt, std::ios::trunc);
            sf << "last_selected_agent_model:  MODEL_PLACEHOLDER_M401\n";
        }
        fs::last_write_time(state_pbtxt, fs::file_time_type::clock::now() + std::chrono::seconds(30));
        ide_watcher.poll("", "Neon chat about archit...");
        expect(ide_watcher.conversation_id() == "conv-a", "switch to conv-a with newer state_pbtxt");
        expect(ide_watcher.raw_model() == "claude-opus-5-5-medium", "newer state_pbtxt M401 must override stale conv-a transcript model");
        // Now switch to conv-b WITHOUT changing state_pbtxt again (same placeholder & mtime)
        ide_watcher.poll("", "Waybar Icon Command Customization - AI...");
        expect(ide_watcher.conversation_id() == "conv-b", "switch to conv-b with same newer state_pbtxt");
        expect(ide_watcher.raw_model() == "claude-opus-5-5-medium", "same newer state_pbtxt M401 must still override stale conv-b Hydrogen transcript");

        sqlite3_close(db);
        fs::remove_all(root);
        std::cout << "Antigravity IDE and CLI watcher checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        fs::remove_all(root);
        std::cerr << e.what() << '\n';
        return 1;
    }
}
