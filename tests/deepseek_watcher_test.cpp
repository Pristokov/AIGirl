#include "deepseek_watcher.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <chrono>
#include <unistd.h>

namespace fs = std::filesystem;
using nlohmann::json;

int main() {
    char pattern[] = "/tmp/aigirl-deepseek-XXXXXX";
    char* dir = mkdtemp(pattern);
    if (!dir) return 1;
    const fs::path root(dir);

    auto expect = [](bool cond, const char* msg) {
        if (!cond) throw std::runtime_error(msg);
    };

    try {
        // 1. YAML default model parser (verified cordis.patch.yml + settings.yaml)
        const std::string patch_yaml = R"(
- id: ui-settings-general
  name: "@deepseek-ai/dsh-client-ui-settings-general"
  config:
    welcomeNoticeVersion: 2026-09-28.1
- id: agent-default-model
  name: "@deepseek-ai/dsh-agent-default-model"
  config:
    provider: deepseek-account
    model: deepseek-flash
)";
        expect(aigirl::DeepSeekMonitor::parse_default_model_yaml(patch_yaml) == "deepseek-flash",
               "parse cordis.patch.yml model");

        const std::string settings_yaml = R"(
llm-pi-ai:
  defaultModel:
    provider: deepseek
    model: "deepseek-v4-pro"
)";
        expect(aigirl::DeepSeekMonitor::parse_default_model_yaml(settings_yaml) == "deepseek-v4-pro",
               "parse settings.yaml defaultModel");

        // 2. Real session_projcache layout on disk
        const fs::path dsh_home = root / ".dsh";
        const fs::path patch_path = dsh_home / "profiles/web/cordis.patch.yml";
        const fs::path cache_dir = dsh_home / "storages/session_projcache/sessions";
        const fs::path sess_dir = dsh_home / "sessions/--ws-app--/session-aaa";
        fs::create_directories(patch_path.parent_path());
        fs::create_directories(cache_dir);
        fs::create_directories(sess_dir);
        std::ofstream(patch_path) << patch_yaml;
        std::ofstream(sess_dir / "session.v4.jsonl.zstd") << "stub";

        const fs::path cache_file = cache_dir / "session-aaa.json";
        auto write_cache = [&](const json& model_sel, const json& turn_boundary,
                               const json& pending_calls, const json& active_questions,
                               const std::string& cwd = "/ws/app") {
            json doc = {
                {"version", 7},
                {"record", {
                    {"identity", {{"formatVersion", 4}, {"createdAt", 1798070724187}, {"cwd", cwd}}},
                    {"rows", {
                        {"workingDirectory", {{"ver", 3}, {"seq", 4}, {"val", cwd}}},
                        {"modelSelection", {{"ver", 3}, {"seq", 4}, {"val", model_sel}}},
                        {"turnBoundary", {{"ver", 2}, {"seq", 4}, {"val", turn_boundary}}},
                        {"sessionStats", {{"ver", 1}, {"seq", 4}, {"val", {{"pendingCalls", pending_calls}}}}},
                        {"userQuestions", {{"ver", 2}, {"seq", 4}, {"val", {{"questions", {{"active", active_questions}, {"settled", json::array()}}}}}}},
                        {"llmRetry", {{"ver", 1}, {"seq", 4}, {"val", json::object()}}}
                    }}
                }}
            };
            std::ofstream out(cache_file, std::ios::trunc);
            out << doc.dump();
        };

        write_cache(
            {{"lastUsed", nullptr}, {"pending", {{"provider", "deepseek-account"}, {"model", "deepseek-v4-pro"}}}},
            {{"openTurnStartSeq", nullptr}, {"lastTurn", 0}},
            json::object(),
            json::array());

        aigirl::DeepSeekMonitor mon;
        mon.set_home_dir(dsh_home.string());
        mon.poll("/ws/app");
        expect(mon.raw_model() == "deepseek-v4-pro", "idle session reads pending model");
        expect(mon.activity() == aigirl::PetState::IDLE, "idle state when openTurnStartSeq is null");
        expect(mon.session().source == aigirl::SessionSource::DEEPSEEK_HARNESS, "source DEEPSEEK_HARNESS");
        expect(mon.session_path() == (sess_dir / "session.v4.jsonl.zstd").string(), "session_path links matching zstd file");
        expect(mon.get_rate_limits().value("status", "") == "unavailable", "rate limits honestly unavailable");

        // Ensure mtime moves forward cleanly for subsequent updates
        auto bump_mtime = [&]() {
            const auto t = fs::last_write_time(cache_file);
            fs::last_write_time(cache_file, t + std::chrono::seconds(2));
        };

        // Open turn -> THINKING
        write_cache(
            {{"lastUsed", {{"provider", "deepseek-account"}, {"model", "deepseek-flash"}}}, {"pending", nullptr}},
            {{"openTurnStartSeq", 10}, {"lastTurn", 0}},
            json::object(),
            json::array());
        bump_mtime();
        mon.poll("/ws/app");
        expect(mon.raw_model() == "deepseek-flash", "fallback to lastUsed model");
        expect(mon.activity() == aigirl::PetState::THINKING, "open turn -> THINKING");
        expect(mon.is_turn_active(), "turn active");

        // Open turn + pending tool call -> WORKING
        write_cache(
            {{"lastUsed", {{"provider", "deepseek-account"}, {"model", "deepseek-flash"}}}, {"pending", nullptr}},
            {{"openTurnStartSeq", 10}, {"lastTurn", 0}},
            {{"call-1", {{"tool", "shell"}}}},
            json::array());
        bump_mtime();
        mon.poll("/ws/app");
        expect(mon.activity() == aigirl::PetState::WORKING, "pendingCalls -> WORKING");

        // Active user question -> NOTIFY
        write_cache(
            {{"lastUsed", {{"provider", "deepseek-account"}, {"model", "deepseek-flash"}}}, {"pending", nullptr}},
            {{"openTurnStartSeq", 10}, {"lastTurn", 0}},
            json::object(),
            json::array({{{"id", "q1"}}}));
        bump_mtime();
        mon.poll("/ws/app");
        expect(mon.activity() == aigirl::PetState::NOTIFY, "active question -> NOTIFY");

        // Turn completed (lastTurn incremented, openTurnStartSeq null) -> TASK_COMPLETE
        write_cache(
            {{"lastUsed", {{"provider", "deepseek-account"}, {"model", "deepseek-flash"}}}, {"pending", nullptr}},
            {{"openTurnStartSeq", nullptr}, {"lastTurn", 1}},
            json::object(),
            json::array());
        bump_mtime();
        mon.poll("/ws/app");
        expect(mon.activity() == aigirl::PetState::TASK_COMPLETE, "turn incremented -> TASK_COMPLETE");
        expect(mon.session().completion_serial == 1, "completion serial incremented");

        // Workspace preference selects matching session over unrelated newer session
        const fs::path other_cache = cache_dir / "session-bbb.json";
        json other = {
            {"version", 7},
            {"record", {
                {"identity", {{"cwd", "/other/ws"}}},
                {"rows", {
                    {"workingDirectory", {{"val", "/other/ws"}}},
                    {"modelSelection", {{"val", {{"pending", {{"model", "deepseek-v4-pro"}}}}}}},
                    {"turnBoundary", {{"val", {{"openTurnStartSeq", 99}, {"lastTurn", 2}}}}}
                }}
            }}
        };
        std::ofstream(other_cache) << other.dump();
        fs::last_write_time(other_cache, fs::last_write_time(cache_file) + std::chrono::seconds(10));
        aigirl::DeepSeekMonitor ws_mon;
        ws_mon.set_home_dir(dsh_home.string());
        ws_mon.poll("/ws/app");
        expect(ws_mon.session_id() == "session-aaa", "workspace hint selects matching session");

        // Settings-only fallback when projcache missing
        const fs::path empty_home = root / "empty_dsh";
        fs::create_directories(empty_home / "profiles/web");
        std::ofstream(empty_home / "profiles/web/cordis.patch.yml") << patch_yaml;
        aigirl::DeepSeekMonitor settings_mon;
        settings_mon.set_home_dir(empty_home.string());
        settings_mon.poll();
        expect(settings_mon.raw_model() == "deepseek-flash", "settings-only fallback model");
        expect(settings_mon.session().reason == "settings_only", "settings_only reason");

        // Direct JSONL stream parsing (turn lifecycle + instant model/selection switch)
        const std::string jsonl_stream =
            R"({"type":"session","version":4,"id":"session-live","createdAt":1798070724187,"cwd":"/ws/live"})" "\n"
            R"({"type":"model/selection","seq":1,"time":1798070789510,"data":{"provider":"deepseek-account","model":"deepseek-v4-pro"}})" "\n"
            R"({"type":"model/selection","seq":2,"time":1798070792410,"data":{"provider":"deepseek-account","model":"deepseek-flash"}})" "\n"
            R"({"type":"turn/start","seq":3,"time":1798070793000})" "\n"
            R"({"type":"tool/call","seq":4,"time":1798070794000,"data":{"name":"shell"}})" "\n";
        const auto parsed_live = aigirl::DeepSeekMonitor::parse_session_jsonl(jsonl_stream);
        expect(parsed_live.parsed_any, "parse_session_jsonl parsed records");
        expect(parsed_live.cwd == "/ws/live", "parse_session_jsonl cwd");
        expect(parsed_live.model == "deepseek-flash", "parse_session_jsonl latest model/selection");
        expect(parsed_live.turn_open && parsed_live.pending_calls == 1, "parse_session_jsonl active tool call");

        // Live plain session.v4.jsonl overrides stale projcache immediately on append
        const fs::path live_home = root / "live_dsh";
        const fs::path live_sess = live_home / "sessions/--ws-live--/session-live";
        fs::create_directories(live_sess);
        const fs::path live_log = live_sess / "session.v4.jsonl";
        std::ofstream(live_log)
            << R"({"type":"session","version":4,"id":"session-live","createdAt":1798070724187,"cwd":"/ws/live"})" << '\n'
            << R"({"type":"model/selection","seq":1,"time":1798070789510,"data":{"provider":"deepseek-account","model":"deepseek-v4-pro"}})" << '\n';
        aigirl::DeepSeekMonitor live_mon;
        live_mon.set_home_dir(live_home.string());
        live_mon.poll("/ws/live");
        expect(live_mon.raw_model() == "deepseek-v4-pro", "live session reads initial model");

        // Append model switch (same mtime possible on fast filesystem -> size change triggers instant re-read!)
        std::ofstream(live_log, std::ios::app)
            << R"({"type":"model/selection","seq":2,"time":1798070795000,"data":{"provider":"deepseek-account","model":"deepseek-flash"}})" << '\n';
        live_mon.poll("/ws/live");
        expect(live_mon.raw_model() == "deepseek-flash", "instant model switch detected on append");

        // Verify libzstd streaming decompression if libzstd is installed on host
        if (aigirl::DeepSeekMonitor::zstd_available()) {
            const fs::path zstd_in = root / "sample.jsonl";
            const fs::path zstd_out = root / "sample.jsonl.zstd";
            std::ofstream(zstd_in) << jsonl_stream;
            const std::string cmd = "zstd -q -f \"" + zstd_in.string() + "\" -o \"" + zstd_out.string() + "\"";
            if (std::system(cmd.c_str()) == 0) {
                std::ifstream zin(zstd_out, std::ios::binary);
                std::string bytes((std::istreambuf_iterator<char>(zin)), std::istreambuf_iterator<char>());
                // Concatenate two frames to verify multi-frame append-only zstd decoding!
                std::string two_frames = bytes + bytes;
                std::string decoded;
                expect(aigirl::DeepSeekMonitor::decompress_zstd_bytes(two_frames.data(), two_frames.size(), decoded),
                       "multi-frame zstd decompression succeeded");
                expect(decoded == jsonl_stream + jsonl_stream, "multi-frame zstd output matches input");
            }
        }

        fs::remove_all(root);
        std::cout << "DeepSeek Harness watcher checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        fs::remove_all(root);
        std::cerr << e.what() << '\n';
        return 1;
    }
}
