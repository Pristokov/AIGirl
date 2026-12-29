#include "claude_watcher.hpp"
#include "platform.hpp"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <unistd.h>
#include <nlohmann/json.hpp>

using aigirl::ClaudeMonitor;
using aigirl::PetState;
using aigirl::TaskState;
using nlohmann::json;
namespace fs = std::filesystem;

static std::string iso_now() {
    auto now = std::time(nullptr);
    char buf[64];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&now));
    return buf;
}

static void expect(bool cond, const char* msg) {
    if (!cond) throw std::runtime_error(msg);
}

int main() {
    char pattern[] = "/tmp/aigirl-claude-XXXXXX";
    char* dir = mkdtemp(pattern);
    if (!dir) return 1;
    const fs::path root(dir);

    try {
        unsetenv("AIGIRL_CLAUDE_TRANSCRIPT");
        const fs::path home = root / ".claude";
        const fs::path proj_a = home / "projects" / "-ws-alpha";
        const fs::path proj_b = home / "projects" / "-ws-beta";
        const fs::path sessions = home / "sessions";
        fs::create_directories(proj_a);
        fs::create_directories(proj_b);
        fs::create_directories(sessions);

        // settings.json fallback model
        std::ofstream(home / "settings.json") << json({{"model", "opus"}, {"theme", "auto"}}).dump() << '\n';

        ClaudeMonitor mon;
        mon.set_home_dir(home.string());
        mon.poll();
        expect(mon.raw_model() == "opus", "settings.json model must populate initial raw_model");
        expect(mon.activity() == PetState::IDLE, "no sessions should stay idle");
        expect(mon.session().state == TaskState::OFFLINE, "no sessions should be offline");

        // Local slash command `/model` stdout (exact format emitted by Claude Code 2.1.357)
        const fs::path tx_a = proj_a / "sess-alpha.jsonl";
        {
            std::ofstream f(tx_a);
            f << json({{"type", "mode"}, {"mode", "normal"}, {"sessionId", "sess-alpha"}}).dump() << '\n';
            f << json({{"type", "user"}, {"isMeta", true}, {"sessionId", "sess-alpha"}, {"cwd", "/ws/alpha"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "user"}, {"content", "<local-command-caveat>caveat</local-command-caveat>"}}}}).dump() << '\n';
            f << json({{"type", "user"}, {"sessionId", "sess-alpha"}, {"cwd", "/ws/alpha"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "user"}, {"content", "<command-name>/model</command-name>"}}}}).dump() << '\n';
            f << json({{"type", "user"}, {"sessionId", "sess-alpha"}, {"cwd", "/ws/alpha"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "user"}, {"content", "<local-command-stdout>Set model to `Sonnet 5.6` and saved as your default for new sessions</local-command-stdout>"}}}}).dump() << '\n';
        }
        mon.poll();
        expect(mon.raw_model() == "Sonnet 5.6", "local-command-stdout model change must update raw_model");
        expect(mon.activity() == PetState::IDLE, "local /model command must not trigger active thinking state");
        expect(mon.session().state == TaskState::IDLE, "local /model command keeps session idle");
        expect(mon.session().source == aigirl::SessionSource::CLAUDE_CLI, "source must be CLAUDE_CLI");

        // Real user prompt starts THINKING; thanks triggers PETTED on live append
        {
            std::ofstream f(tx_a, std::ios::app);
            f << json({{"type", "user"}, {"uuid", "u1"}, {"sessionId", "sess-alpha"}, {"cwd", "/ws/alpha"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "user"}, {"content", "Fix the bug please"}}}}).dump() << '\n';
        }
        mon.poll();
        expect(mon.activity() == PetState::THINKING, "user prompt must enter THINKING");
        expect(mon.session().state == TaskState::THINKING, "session state must be THINKING");

        // Assistant Read tool_use with claude-sonnet-5-6 -> READING
        {
            std::ofstream f(tx_a, std::ios::app);
            f << json({{"type", "assistant"}, {"sessionId", "sess-alpha"}, {"perTurnEffort", "high"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "assistant"}, {"model", "claude-sonnet-5-6"}, {"stop_reason", "tool_use"},
                                    {"content", json::array({{{"type", "tool_use"}, {"id", "t1"}, {"name", "Read"}, {"input", json::object()}}})}}}}).dump() << '\n';
        }
        mon.poll();
        expect(mon.raw_model() == "claude-sonnet-5-6", "assistant message.model must update raw_model");
        expect(mon.session().effort == "high", "perTurnEffort must be captured");
        expect(mon.activity() == PetState::READING, "Read tool_use must set READING");
        expect(mon.session().state == TaskState::TOOL_CALL, "tool_use state must be TOOL_CALL");

        // Tool result clears Read and resumes THINKING
        {
            std::ofstream f(tx_a, std::ios::app);
            f << json({{"type", "user"}, {"uuid", "u2"}, {"sessionId", "sess-alpha"}, {"timestamp", iso_now()},
                       {"message", {{"role", "user"}, {"content", json::array({{{"type", "tool_result"}, {"tool_use_id", "t1"}, {"content", "ok"}}})}}}}).dump() << '\n';
        }
        mon.poll();
        expect(mon.activity() == PetState::THINKING, "tool_result must return to THINKING");

        // Assistant Bash/Edit tool_use with claude-opus-5-6 -> WORKING
        {
            std::ofstream f(tx_a, std::ios::app);
            f << json({{"type", "assistant"}, {"sessionId", "sess-alpha"}, {"timestamp", iso_now()},
                       {"message", {{"role", "assistant"}, {"model", "claude-opus-5-6"}, {"stop_reason", "tool_use"},
                                    {"content", json::array({{{"type", "tool_use"}, {"id", "t2"}, {"name", "Edit"}, {"input", json::object()}}})}}}}).dump() << '\n';
        }
        mon.poll();
        expect(mon.raw_model() == "claude-opus-5-6", "assistant model switch to opus-5-6 must update raw_model");
        expect(mon.activity() == PetState::WORKING, "Edit tool_use must set WORKING");

        // AskUserQuestion -> NOTIFY / WAITING_APPROVAL
        {
            std::ofstream f(tx_a, std::ios::app);
            f << json({{"type", "assistant"}, {"sessionId", "sess-alpha"}, {"timestamp", iso_now()},
                       {"message", {{"role", "assistant"}, {"model", "claude-opus-5-6"}, {"stop_reason", "tool_use"},
                                    {"content", json::array({{{"type", "tool_use"}, {"id", "t3"}, {"name", "AskUserQuestion"}, {"input", json::object()}}})}}}}).dump() << '\n';
        }
        mon.poll();
        expect(mon.activity() == PetState::NOTIFY, "AskUserQuestion must set NOTIFY");
        expect(mon.session().state == TaskState::WAITING_APPROVAL, "AskUserQuestion must set WAITING_APPROVAL");

        // Resolve tool call and finish turn with system turn_duration
        {
            std::ofstream f(tx_a, std::ios::app);
            f << json({{"type", "user"}, {"uuid", "u3"}, {"sessionId", "sess-alpha"}, {"timestamp", iso_now()},
                       {"message", {{"role", "user"}, {"content", json::array({{{"type", "tool_result"}, {"tool_use_id", "t2"}, {"content", "ok"}},
                                                                               {{"type", "tool_result"}, {"tool_use_id", "t3"}, {"content", "yes"}}})}}}}).dump() << '\n';
            f << json({{"type", "system"}, {"subtype", "turn_duration"}, {"sessionId", "sess-alpha"},
                       {"timestamp", iso_now()}, {"durationMs", 4200}}).dump() << '\n';
        }
        const auto prev_serial = mon.session().completion_serial;
        mon.poll();
        expect(mon.activity() == PetState::IDLE, "turn_duration must return to IDLE");
        expect(mon.session().state == TaskState::COMPLETED, "turn_duration must mark COMPLETED");
        expect(mon.session().completion_serial == prev_serial + 1, "turn_duration must increment completion_serial");

        // Synthetic billing_error must NOT overwrite claude-opus-5-6 and must report ERROR
        {
            std::ofstream f(tx_a, std::ios::app);
            f << json({{"type", "assistant"}, {"sessionId", "sess-alpha"}, {"error", "billing_error"},
                       {"isApiErrorMessage", true}, {"timestamp", iso_now()},
                       {"message", {{"role", "assistant"}, {"model", "<synthetic>"}, {"stop_reason", "stop_sequence"},
                                    {"content", json::array({{{"type", "text"}, {"text", "Credit balance low"}}})}}}}).dump() << '\n';
        }
        mon.poll();
        expect(mon.raw_model() == "claude-opus-5-6", "<synthetic> model must never overwrite real model");
        expect(mon.session().state == TaskState::ERROR, "billing_error must set ERROR");

        // Live PID session file prioritizes sess-beta over newer mtime on sess-alpha
        const fs::path tx_b = proj_b / "sess-beta.jsonl";
        {
            std::ofstream f(tx_b);
            f << json({{"type", "assistant"}, {"sessionId", "sess-beta"}, {"cwd", "/ws/beta"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "assistant"}, {"model", "claude-sonnet-5-6"}, {"stop_reason", "end_turn"},
                                    {"content", json::array({{{"type", "text"}, {"text", "done"}}})}}}}).dump() << '\n';
        }
        const auto old_time = fs::file_time_type::clock::now() - std::chrono::seconds(60);
        fs::last_write_time(tx_b, old_time);
        const pid_t self_pid = aigirl::current_process_id();
        std::ofstream(sessions / (std::to_string(self_pid) + ".json"))
            << json({{"pid", self_pid}, {"sessionId", "sess-beta"}, {"cwd", "/ws/beta"}}).dump() << '\n';

        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        mon.poll();
        expect(mon.session_id() == "sess-beta", "live PID session file must prioritize active session");
        expect(mon.raw_model() == "claude-sonnet-5-6", "switched session must report its own model");

        // Thanks detection on live user message
        {
            std::ofstream f(tx_b, std::ios::app);
            f << json({{"type", "user"}, {"uuid", "u-thx"}, {"sessionId", "sess-beta"}, {"cwd", "/ws/beta"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "user"}, {"content", "Спасибо большое!"}}}}).dump() << '\n';
        }
        mon.poll();
        expect(mon.activity() == PetState::PETTED, "thanks message must trigger PETTED state");

        // Stale turn (>300s) must fall back to IDLE
        const fs::path stale_tx = proj_a / "sess-stale.jsonl";
        {
            std::ofstream f(stale_tx);
            f << json({{"type", "user"}, {"uuid", "u-old"}, {"sessionId", "sess-stale"}, {"cwd", "/ws/alpha"},
                       {"timestamp", "2020-01-01T00:00:00Z"},
                       {"message", {{"role", "user"}, {"content", "old task"}}}}).dump() << '\n';
        }
        fs::last_write_time(stale_tx, fs::file_time_type::clock::now() - std::chrono::seconds(600));
        setenv("AIGIRL_CLAUDE_TRANSCRIPT", stale_tx.c_str(), 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        mon.poll();
        expect(mon.activity() == PetState::IDLE, "stale abandoned turn must fall back to IDLE");
        unsetenv("AIGIRL_CLAUDE_TRANSCRIPT");

        // Truncation resets session state cleanly
        {
            std::ofstream f(tx_b, std::ios::trunc);
            f << json({{"type", "assistant"}, {"sessionId", "sess-beta"}, {"cwd", "/ws/beta"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "assistant"}, {"model", "claude-opus-5-6"}, {"stop_reason", "end_turn"},
                                    {"content", json::array({{{"type", "text"}, {"text", "fresh"}}})}}}}).dump() << '\n';
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        mon.poll();
        expect(mon.raw_model() == "claude-opus-5-6", "truncating transcript must re-read new model");

        // Rate limits parser: official Claude Code statusLine JSON payload (no API key required)
        {
            const double now_ep = 1800000000.0;
            const json payload = {
                {"rate_limits", {
                    {"five_hour", {{"used_percentage", 34.5}, {"resets_at", 1800003600}}},
                    {"seven_day", {{"used_percentage", 12.0}, {"resets_at", 1799999000}}} // expired!
                }},
                {"cost", {{"total_cost_usd", 0.42}}},
                {"context_window", {{"used_percentage", 22.4}}}
            };
            const auto parsed = ClaudeMonitor::parse_rate_limits_json(payload, now_ep);
            expect(parsed.value("source", "") == "claude", "source must be claude");
            expect(std::abs(parsed["primary"]["remaining_percent"].get<double>() - 65.5) < 0.01, "five_hour remaining percent mismatch");
            expect(parsed["primary"]["window_minutes"].get<int>() == 300, "five_hour window must be 300m");
            expect(parsed["primary"]["resets_at"].get<long long>() == 1800003600LL, "five_hour resets_at mismatch");
            expect(parsed["secondary"]["remaining_percent"].is_null(), "expired seven_day window must clear remaining_percent");
            expect(parsed["secondary"]["window_minutes"].get<int>() == 10080, "seven_day window must be 10080m");
            expect(std::abs(parsed["session_cost_usd"].get<double>() - 0.42) < 0.001, "session_cost_usd mismatch");
            expect(std::abs(parsed["context_used_percent"].get<double>() - 22.4) < 0.01, "context_used_percent mismatch");
        }

        // Hook installation preserves existing statusLine, rejects corrupt settings.json, and restores on remove
        {
            const fs::path bad_home = root / "bad_claude";
            fs::create_directories(bad_home);
            std::ofstream(bad_home / "settings.json") << "{broken json";
            std::string err;
            expect(!ClaudeMonitor::install_limits_hook(bad_home.string(), err), "corrupt settings.json must be rejected");
            expect(!err.empty(), "rejected corrupt settings.json must return error");
            {
                std::ifstream bf(bad_home / "settings.json");
                std::string body((std::istreambuf_iterator<char>(bf)), std::istreambuf_iterator<char>());
                expect(body == "{broken json", "corrupt settings.json must not be modified");
            }

            const fs::path hook_home = root / "hook_claude";
            fs::create_directories(hook_home);
            const fs::path chain_out = hook_home / "chain.log";
            const std::string orig_cmd = "cat > '" + chain_out.string() + "' && echo ORIGINAL_LINE";
            std::ofstream(hook_home / "settings.json") << json({
                {"model", "opus"},
                {"statusLine", {{"type", "command"}, {"command", orig_cmd}}}
            }).dump(2) << '\n';

            expect(!ClaudeMonitor::is_limits_hook_installed(hook_home.string()), "hook must start uninstalled");
            expect(ClaudeMonitor::install_limits_hook(hook_home.string(), err), "install_limits_hook must succeed");
            expect(ClaudeMonitor::is_limits_hook_installed(hook_home.string()), "hook must report installed");
            expect(fs::exists(hook_home / "settings.json.aigirl-backup"), "backup file must be created");

            // Execute installed hook script: payload WITH rate_limits updates cache & chains stdout
            const fs::path cache_file = hook_home / "aigirl-rate-limits.json";
            const long long future_5h = static_cast<long long>(std::time(nullptr)) + 3600;
            const long long future_7d = static_cast<long long>(std::time(nullptr)) + 86400;
            const json with_rl = {
                {"rate_limits", {
                    {"five_hour", {{"used_percentage", 25.0}, {"resets_at", future_5h}}},
                    {"seven_day", {{"used_percentage", 40.0}, {"resets_at", future_7d}}}
                }}
            };
            const fs::path stdin_1 = hook_home / "in1.json";
            std::ofstream(stdin_1) << with_rl.dump() << '\n';
            const std::string cmd_1 = "sh '" + (hook_home / "aigirl-statusline.sh").string() + "' < '" + stdin_1.string() + "' > '" + (hook_home / "out1.txt").string() + "'";
            expect(std::system(cmd_1.c_str()) == 0, "hook script execution must succeed");
            expect(fs::exists(cache_file), "hook script must write aigirl-rate-limits.json");
            {
                std::ifstream of(hook_home / "out1.txt");
                std::string out_line;
                std::getline(of, out_line);
                expect(out_line == "ORIGINAL_LINE", "hook script must forward chained statusLine stdout");
            }

            // Execute hook with payload WITHOUT rate_limits: must NOT clobber cached quotas
            const fs::path stdin_2 = hook_home / "in2.json";
            std::ofstream(stdin_2) << json({{"model", {{"display_name", "Claude"}}}}).dump() << '\n';
            const std::string cmd_2 = "sh '" + (hook_home / "aigirl-statusline.sh").string() + "' < '" + stdin_2.string() + "'";
            expect(std::system(cmd_2.c_str()) == 0, "hook script without rate_limits must succeed");

            // Local usage counters with message.id deduplication
            fs::create_directories(hook_home / "projects" / "-ws-tok");
            const fs::path tok_tx = hook_home / "projects" / "-ws-tok" / "tok-1.jsonl";
            {
                std::ofstream tf(tok_tx);
                tf << json({{"type", "assistant"}, {"sessionId", "tok-1"}, {"timestamp", iso_now()},
                            {"message", {{"id", "msg_dup"}, {"role", "assistant"}, {"model", "claude-opus-5-6"},
                                         {"usage", {{"input_tokens", 100}, {"output_tokens", 50},
                                                    {"cache_read_input_tokens", 200}, {"cache_creation_input_tokens", 0}}}}}}).dump() << '\n';
                tf << json({{"type", "assistant"}, {"sessionId", "tok-1"}, {"timestamp", iso_now()},
                            {"message", {{"id", "msg_dup"}, {"role", "assistant"}, {"model", "claude-opus-5-6"},
                                         {"usage", {{"input_tokens", 100}, {"output_tokens", 50},
                                                    {"cache_read_input_tokens", 200}, {"cache_creation_input_tokens", 0}}}}}}).dump() << '\n';
            }

            ClaudeMonitor hmon;
            hmon.set_home_dir(hook_home.string());
            hmon.poll();
            const auto rl = hmon.get_rate_limits();
            expect(rl.value("usage_status", "") == "available", "ClaudeMonitor must report available limits from hook cache");
            expect(rl.value("hook_installed", false), "ClaudeMonitor must report hook_installed=true");
            expect(std::abs(rl["primary"]["remaining_percent"].get<double>() - 75.0) < 0.01, "hook 5h remaining must stay 75% after non-rl update");
            expect(std::abs(rl["secondary"]["remaining_percent"].get<double>() - 60.0) < 0.01, "hook 7d remaining must stay 60%");
            expect(rl.value("five_hour_messages", 0) == 1, "local 5h message count must dedup message.id");
            expect(rl.value("five_hour_tokens", 0) == 350, "local 5h token count must sum unique message usage");

            // Remove restores original statusLine verbatim
            expect(ClaudeMonitor::remove_limits_hook(hook_home.string(), err), "remove_limits_hook must succeed");
            expect(!ClaudeMonitor::is_limits_hook_installed(hook_home.string()), "hook must be uninstalled");
            {
                std::ifstream sf(hook_home / "settings.json");
                auto restored = json::parse(sf);
                expect(restored["statusLine"]["command"] == orig_cmd, "remove_limits_hook must restore original statusLine command");
            }
        }

        fs::remove_all(root);
        std::cout << "Claude Code CLI watcher checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        fs::remove_all(root);
        std::cerr << e.what() << '\n';
        return 1;
    }
}
