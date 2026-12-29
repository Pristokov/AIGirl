#include "watcher.hpp"
#include "characters/catalog.hpp"

#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

using aigirl::AppConfig;
using aigirl::BindingTarget;
using aigirl::EnvKind;
using aigirl::EnvironmentContext;
using aigirl::ModelWatcher;
using aigirl::PetState;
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
    char pattern[] = "/tmp/aigirl-unified-XXXXXX";
    char* dir = mkdtemp(pattern);
    if (!dir) return 1;
    const fs::path root(dir);

    try {
        const fs::path sprites = root / "sprites";
        for (const auto& m : {"4-hydrogen", "4-neon", "6.1-sol", "6.2-sol",
                              "claude-5.6-opus", "claude-5.6-sonnet", "claude-5.5-opus", "claude-5.5-sonnet",
                              "claude-5.5-haiku", "claude-5.2-fable"}) {
            fs::create_directories(sprites / m);
            std::ofstream(sprites / m / "idle_1.png") << "fixture";
        }
        setenv("AIGIRL_SPRITES_DIR", sprites.c_str(), 1);
        setenv("AIGIRL_NO_CONFIG", "1", 1);

        const fs::path agy_app = root / "agy_app";
        const fs::path agy_cli = root / "agy_cli";
        const fs::path agy_logs = root / "agy_logs";
        const fs::path codex_home = root / "codex";
        fs::create_directories(agy_app / "brain/c1/.system_generated/logs");
        fs::create_directories(agy_cli / "brain/c2/.system_generated/logs");
        fs::create_directories(agy_logs);
        fs::create_directories(codex_home / "sessions/2026/12/01");
        setenv("AIGIRL_AGY_APP_HOME", agy_app.c_str(), 1);
        setenv("AIGIRL_AGY_CLI_HOME", agy_cli.c_str(), 1);
        setenv("AIGIRL_AGY_IDE_LOGS", agy_logs.c_str(), 1);
        setenv("CODEX_HOME", codex_home.c_str(), 1);
        unsetenv("CODEXGIRL_SESSION_FILE");
        unsetenv("AIGIRL_CODEX_SESSION_FILE");

        // Populate Antigravity App (idle, 4-hydrogen)
        {
            std::ofstream f(agy_app / "brain/c1/.system_generated/logs/transcript.jsonl");
            f << json({{"step_index", 0}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"}, {"created_at", iso_now()}, {"model", "gemini-4-hydrogen-xhigh"}}).dump() << '\n';
        }
        // Populate Codex App (working, gpt-6.2-sol)
        {
            std::ofstream f(codex_home / "sessions/2026/12/01/rollout-app.jsonl");
            f << json({{"timestamp", iso_now()}, {"type", "session_meta"}, {"payload", {{"id", "t1"}, {"source", "vscode"}, {"originator", "Codex Desktop"}, {"cwd", "/ws/proj"}}}}).dump() << '\n';
            f << json({{"timestamp", iso_now()}, {"type", "turn_context"}, {"payload", {{"model", "gpt-6.2-sol"}}}}).dump() << '\n';
            f << json({{"timestamp", iso_now()}, {"type", "event_msg"}, {"payload", {{"type", "task_started"}}}}).dump() << '\n';
            f << json({{"timestamp", iso_now()}, {"type", "response_item"}, {"payload", {{"type", "custom_tool_call"}, {"name", "apply_patch"}, {"call_id", "p1"}, {"input", "patch"}}}}).dump() << '\n';
        }

        AppConfig cfg;
        cfg.target = BindingTarget::AUTO;
        cfg.multi_agent_mascots = true;
        ModelWatcher watcher(cfg);
        watcher.set_use_system_context(false);

        // Focus on Antigravity App -> switches to Antigravity App even though Codex App is working,
        // and because both Antigravity and Codex are running in AUTO mode, Codex App appears as secondary mascot!
        EnvironmentContext ctx;
        ctx.processes.antigravity_app = true;
        ctx.processes.codex_app = false;
        ctx.focused_env = EnvKind::ANTIGRAVITY_APP;
        watcher.set_environment_context(ctx);
        watcher.poll();
        expect(watcher.get_active_env() == EnvKind::ANTIGRAVITY_APP, "focus must prioritize Antigravity App");
        expect(!watcher.get_secondary_env().has_value(), "single running agent must not spawn secondary mascot");

        // Now second AI agent (Codex App) opens!
        ctx.processes.codex_app = true;
        watcher.set_environment_context(ctx);
        watcher.poll();
        expect(watcher.get_active_env() == EnvKind::ANTIGRAVITY_APP, "focus must prioritize Antigravity App");
        expect(watcher.get_current_character() == "4-hydrogen", "Antigravity App character must be 4-hydrogen");
        expect(watcher.get_display_activity() == PetState::IDLE, "Antigravity App is idle");
        expect(watcher.get_secondary_env() == EnvKind::CODEX_APP, "second running agent (Codex App) must appear as secondary");
        expect(watcher.get_secondary_character() == "6.2-sol", "secondary mascot must reflect active Codex model");
        expect(watcher.get_secondary_display_activity() == PetState::WORKING, "secondary mascot must track Codex activity");

        // Disabling multi_agent_mascots hides secondary mascot and keeps last focused agent when hovering unrelated windows (e.g. Firefox)
        cfg.multi_agent_mascots = false;
        watcher.set_config(cfg);
        expect(!watcher.get_secondary_env().has_value(), "disabling multi_agent_mascots must hide secondary");
        ctx.focused_env = std::nullopt;
        watcher.set_environment_context(ctx);
        watcher.poll();
        expect(watcher.get_active_env() == EnvKind::ANTIGRAVITY_APP,
               "single-mascot mode must keep last focused Antigravity when moving focus to Firefox");
        ctx.focused_env = EnvKind::CODEX_APP;
        watcher.set_environment_context(ctx);
        watcher.poll();
        expect(watcher.get_active_env() == EnvKind::CODEX_APP,
               "focusing Codex in single-mascot mode switches to Codex");
        ctx.focused_env = EnvKind::ANTIGRAVITY_APP;
        watcher.set_environment_context(ctx);
        watcher.poll();
        cfg.multi_agent_mascots = true;
        watcher.set_config(cfg);
        expect(watcher.get_secondary_env() == EnvKind::CODEX_APP, "re-enabling multi_agent_mascots restores secondary");

        // Unfocus into unrelated browser -> Auto prefers active Codex App working turn, Antigravity becomes secondary
        ctx.focused_env = std::nullopt;
        watcher.set_environment_context(ctx);
        watcher.poll();
        expect(watcher.get_active_env() == EnvKind::CODEX_APP, "unfocused auto must pick active Codex App");
        expect(watcher.get_current_character() == "6.2-sol", "Codex App character must be 6.2-sol");
        expect(watcher.get_display_activity() == PetState::WORKING, "Codex App is working");
        expect(watcher.get_secondary_env() == EnvKind::ANTIGRAVITY_APP, "Antigravity App must become secondary when Codex is primary");
        expect(watcher.get_secondary_character() == "4-hydrogen", "secondary mascot must keep 4-hydrogen");

        // Closing Antigravity leaves only Codex (no secondary)
        ctx.processes.antigravity_app = false;
        watcher.set_environment_context(ctx);
        watcher.poll();
        expect(!watcher.get_secondary_env().has_value(), "closing second agent must remove secondary mascot");
        ctx.processes.antigravity_app = true;
        watcher.set_environment_context(ctx);
        watcher.poll();

        // Explicit binding to Antigravity App locks it regardless of active Codex turn (no secondary)
        cfg.target = BindingTarget::ANTIGRAVITY_APP;
        watcher.set_config(cfg);
        expect(watcher.get_active_env() == EnvKind::ANTIGRAVITY_APP, "explicit binding locks Antigravity App");
        expect(watcher.get_current_character() == "4-hydrogen", "locked character stays 4-hydrogen");
        expect(!watcher.get_secondary_env().has_value(), "explicit single-env binding must not show secondary");

        // Bound window mode (e.g., custom IDE window bound to Codex App)
        cfg.target = BindingTarget::BOUND_WINDOW;
        cfg.window.wm_class = "Unity";
        cfg.window.target_env = EnvKind::CODEX_APP;
        watcher.set_config(cfg);
        expect(watcher.get_active_env() == EnvKind::CODEX_APP, "bound window routes to Codex App");
        expect(watcher.get_display_activity() == PetState::WORKING, "bound window tracks Codex App activity");

        // Unbind Codex tracking via per-provider switches -> even working Codex App is ignored
        cfg.target = BindingTarget::AUTO;
        cfg.window = aigirl::WindowBinding{};
        cfg.track_codex_app = false;
        cfg.track_codex_cli = false;
        cfg.track_antigravity_app = true;
        cfg.track_antigravity_cli = true;
        watcher.set_config(cfg);
        expect(watcher.get_active_env() == EnvKind::ANTIGRAVITY_APP, "unbinding Codex must pick Antigravity App");
        expect(watcher.get_current_character() == "4-hydrogen", "unbinding Codex must switch character to 4-hydrogen");

        // Re-enable Codex and unbind Antigravity -> even focused Antigravity window stays on Codex App
        cfg.track_antigravity_app = false;
        cfg.track_antigravity_cli = false;
        cfg.track_codex_app = true;
        ctx.focused_env = EnvKind::ANTIGRAVITY_APP;
        watcher.set_environment_context(ctx);
        watcher.set_config(cfg);
        expect(watcher.get_active_env() == EnvKind::CODEX_APP, "unbinding Antigravity must keep Codex App");
        expect(watcher.get_current_character() == "6.2-sol", "unbinding Antigravity keeps 6.2-sol");

        // Antigravity multi-group usage normalization & switching with Codex
        cfg.track_antigravity_app = true;
        cfg.track_codex_app = true;
        cfg.target = BindingTarget::ANTIGRAVITY_APP;
        watcher.set_config(cfg);
        watcher.update_antigravity_limits(json({
            {"groups", {
                {
                    {"name", "Other Models"},
                    {"description", "Other compute pool"},
                    {"buckets", {
                        {{"id", "other-5h"}, {"window", "5h"}, {"remaining_fraction", 0.22}, {"reset_time", "2099-12-02T01:00:00Z"}},
                        {{"id", "other-weekly"}, {"window", "weekly"}, {"remaining_fraction", 0.61}, {"reset_time", "2099-12-08T09:43:52Z"}}
                    }}
                },
                {
                    {"name", "Gemini Models"},
                    {"description", "Models within this group: Gemini 4 Hydrogen"},
                    {"buckets", {
                        {{"id", "gemini-5h"}, {"window", "5h"}, {"remaining_fraction", 0.45}, {"reset_time", "2099-12-02T00:52:41Z"}},
                        {{"id", "gemini-weekly"}, {"window", "weekly"}, {"remaining_fraction", 0.85}, {"reset_time", "2099-12-08T09:43:52Z"}}
                    }}
                }
            }}
        }));
        auto agy_rl = watcher.get_rate_limits();
        expect(agy_rl.value("source", "") == "antigravity", "Antigravity rate limits source mismatch");
        expect(std::abs(agy_rl["primary"]["remaining_percent"].get<double>() - 45.0) < 0.01, "Antigravity 5h pct mismatch");
        expect(std::abs(agy_rl["secondary"]["remaining_percent"].get<double>() - 85.0) < 0.01, "Antigravity weekly pct mismatch");

        watcher.set_forced_character("6.2-sol");
        expect(watcher.get_rate_limits() == agy_rl, "Codex character must preserve the active Antigravity limits");
        cfg.target = BindingTarget::CODEX_APP;
        watcher.set_config(cfg);
        watcher.update_account_limits({{"primary", {{"usedPercent", 31}}}, {"secondary", {{"usedPercent", 18}}}});
        const auto codex_rl = watcher.get_rate_limits();
        expect(codex_rl["primary"]["remaining_percent"] == 69, "Codex quota is available");
        watcher.set_forced_character("4-hydrogen");
        expect(watcher.get_current_character() == "4-hydrogen", "manual Hydrogen character is applied");
        expect(watcher.get_rate_limits() == codex_rl, "Hydrogen character must preserve the active Codex limits");
        watcher.set_forced_character(std::nullopt);
        cfg.target = BindingTarget::ANTIGRAVITY_APP;
        watcher.set_config(cfg);

        // Expired Antigravity reset_time blanks percentage until refresh
        watcher.update_antigravity_limits(json({
            {"groups", {{
                {"name", "Gemini Models"},
                {"description", "Gemini 4 Hydrogen"},
                {"buckets", {
                    {{"id", "gemini-5h"}, {"window", "5h"}, {"remaining_fraction", 0.10}, {"reset_time", "2020-01-01T00:00:00Z"}},
                    {{"id", "gemini-weekly"}, {"window", "weekly"}, {"remaining_fraction", 0.90}, {"reset_time", "2099-12-08T09:43:52Z"}}
                }}
            }}}
        }));
        auto expired_rl = watcher.get_rate_limits();
        expect(expired_rl["primary"]["remaining_percent"].is_null(), "expired Antigravity 5h window must clear remaining_percent");
        expect(std::abs(expired_rl["secondary"]["remaining_percent"].get<double>() - 90.0) < 0.01, "non-expired weekly must remain");
        watcher.update_antigravity_limits({{"usage_status", "region_unavailable"}});
        const auto denied = watcher.get_rate_limits();
        expect(denied.value("usage_status", "") == "region_unavailable", "Antigravity quota denial reaches the UI");
        expect(!denied.contains("primary") && !denied.contains("secondary"), "Antigravity denial clears stale percentages");

        // CamelCase Antigravity usage fields and model-family group selection (e.g. 4-neon -> Gemini Models)
        {
            std::ofstream f(agy_app / "brain/c1/.system_generated/logs/transcript.jsonl", std::ios::app);
            f << json({{"step_index", 1}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"}, {"created_at", iso_now()}, {"model", "4-neon"}}).dump() << '\n';
        }
        watcher.poll();
        watcher.update_antigravity_limits(json({
            {"groups", {
                {
                    {"displayName", "Claude and GPT models"},
                    {"description", "Models within this group: Claude Sonnet, Claude Opus"},
                    {"buckets", {
                        {{"bucketId", "3p-5h"}, {"displayName", "Five Hour Limit"}, {"window", "5h"}, {"remainingFraction", 0.15}, {"resetTime", "2099-12-02T01:00:00Z"}},
                        {{"bucketId", "3p-weekly"}, {"displayName", "Weekly Limit"}, {"window", "weekly"}, {"remainingFraction", 0.25}, {"resetTime", "2099-12-08T09:43:52Z"}}
                    }}
                },
                {
                    {"displayName", "Gemini Models"},
                    {"description", "Models within this group: Gemini Flash, Gemini Pro"},
                    {"buckets", {
                        {{"bucketId", "gemini-5h"}, {"displayName", "Five Hour Limit"}, {"window", "5h"}, {"remainingFraction", 0.72}, {"resetTime", "2099-12-02T01:00:00Z"}},
                        {{"bucketId", "gemini-weekly"}, {"displayName", "Weekly Limit"}, {"window", "weekly"}, {"remainingFraction", 0.91}, {"resetTime", "2099-12-08T09:43:52Z"}}
                    }}
                }
            }}
        }));
        const auto camel_rl = watcher.get_rate_limits();
        expect(camel_rl.value("group", "") == "Gemini Models", "4-neon must match Gemini Models group via family keyword");
        expect(std::abs(camel_rl["primary"]["remaining_percent"].get<double>() - 72.0) < 0.01, "camelCase remainingFraction 5h mismatch");
        expect(std::abs(camel_rl["secondary"]["remaining_percent"].get<double>() - 91.0) < 0.01, "camelCase remainingFraction weekly mismatch");

        // Verify secondary completion callback and independent per-env rate limits when both agents run
        cfg.target = BindingTarget::AUTO;
        cfg.track_antigravity_app = true;
        cfg.track_codex_app = true;
        cfg.multi_agent_mascots = true;
        ctx.processes.antigravity_app = true;
        ctx.processes.codex_app = true;
        ctx.focused_env = EnvKind::ANTIGRAVITY_APP;
        watcher.set_environment_context(ctx);
        watcher.set_config(cfg);
        int secondary_completions = 0;
        watcher.set_on_secondary_completed([&] { ++secondary_completions; });
        expect(watcher.get_active_env() == EnvKind::ANTIGRAVITY_APP, "primary must be Antigravity");
        expect(watcher.get_secondary_env() == EnvKind::CODEX_APP, "secondary must be Codex");
        expect(watcher.get_rate_limits_for(EnvKind::CODEX_APP)["primary"]["remaining_percent"] == 69,
               "per-env Codex rate limits must be available while Antigravity is primary");
        {
            std::ofstream f(codex_home / "sessions/2026/12/01/rollout-app.jsonl", std::ios::app);
            f << json({{"timestamp", iso_now()}, {"type", "event_msg"}, {"payload", {{"type", "task_complete"}}}}).dump() << '\n';
        }
        watcher.poll();
        expect(secondary_completions == 1, "secondary agent completing a turn must trigger on_secondary_completed");

        // Independent manual character override for first and second agent
        watcher.set_forced_character_for(EnvKind::ANTIGRAVITY_APP, "4-hydrogen");
        watcher.set_forced_character_for(EnvKind::CODEX_APP, "6.1-sol");
        expect(watcher.get_character_for(EnvKind::ANTIGRAVITY_APP) == "4-hydrogen", "forced first agent character mismatch");
        expect(watcher.get_character_for(EnvKind::CODEX_APP) == "6.1-sol", "forced second agent character mismatch");
        expect(watcher.get_secondary_character() == "6.1-sol", "secondary character must reflect forced Codex override");
        expect(watcher.get_forced_character() == "4-hydrogen", "get_forced_character must reflect per-provider override");
        // Regression: single-agent set_forced_character must not be shadowed by per-provider override
        watcher.set_forced_character("4-neon");
        expect(watcher.get_character_for(EnvKind::ANTIGRAVITY_APP) == "4-neon", "set_forced_character must override prior per-provider character");
        expect(watcher.get_character_for(EnvKind::CODEX_APP) == "6.1-sol", "set_forced_character must not overwrite other provider");
        watcher.set_forced_character_for(EnvKind::CODEX_APP, std::nullopt);
        expect(watcher.get_character_for(EnvKind::ANTIGRAVITY_APP) == "4-neon", "clearing second agent must preserve first override");
        expect(watcher.get_character_for(EnvKind::CODEX_APP) == "6.2-sol", "clearing second agent restores Codex model character");
        watcher.set_forced_character_for(EnvKind::ANTIGRAVITY_APP, std::nullopt);
        expect(!watcher.get_forced_character().has_value(), "clearing active provider restores auto mode");

        // Regression: switching workspace focus between Antigravity and Codex in multi-agent mode
        // must update secondary_env_ BEFORE invoking on_env_changed/on_activity_changed callbacks
        // so PetWindow::sync_companion never observes active == secondary and swaps mascot positions.
        bool saw_callback_inconsistency = false;
        int switch_callbacks = 0;
        auto check_pair = [&] {
            ++switch_callbacks;
            const auto a = watcher.get_active_env();
            const auto s = watcher.get_secondary_env();
            if (!s || is_antigravity_env(a) == is_antigravity_env(*s)) {
                saw_callback_inconsistency = true;
            }
        };
        watcher.set_on_env_changed([&](EnvKind) { check_pair(); });
        watcher.set_on_activity_changed([&](PetState, const std::string&) { check_pair(); });
        ctx.focused_env = EnvKind::CODEX_APP;
        watcher.set_environment_context(ctx);
        watcher.poll();
        expect(watcher.get_active_env() == EnvKind::CODEX_APP, "active must switch to Codex on focus");
        expect(watcher.get_secondary_env() == EnvKind::ANTIGRAVITY_APP, "secondary must switch to Antigravity");
        ctx.focused_env = EnvKind::ANTIGRAVITY_APP;
        watcher.set_environment_context(ctx);
        watcher.poll();
        expect(switch_callbacks > 0, "callbacks must fire on workspace focus switch");
        expect(!saw_callback_inconsistency, "active_env and secondary_env must never share provider during callbacks");

        // Regression: an abandoned/crashed Codex CLI rollout stuck in TOOL_CALL (READING)
        // must not hijack active_env when Codex CLI is not running and focus moves to an unrelated window.
        {
            std::ofstream f(codex_home / "sessions/2026/12/01/rollout-stale-cli.jsonl");
            f << json({{"timestamp", "2026-12-01T00:00:01Z"}, {"type", "session_meta"},
                       {"payload", {{"id", "stale-cli"}, {"source", "exec"}, {"originator", "codex_exec"}, {"cwd", "/tmp/old"}}}}).dump() << '\n';
            f << json({{"timestamp", "2026-12-01T00:00:02Z"}, {"type", "turn_context"},
                       {"payload", {{"model", "gpt-6.2-sol"}}}}).dump() << '\n';
            f << json({{"timestamp", "2026-12-01T00:00:03Z"}, {"type", "event_msg"},
                       {"payload", {{"type", "task_started"}, {"turn_id", "stale-turn"}}}}).dump() << '\n';
            f << json({{"timestamp", "2026-12-01T00:00:04Z"}, {"type", "response_item"},
                       {"payload", {{"type", "custom_tool_call"}, {"name", "exec"}, {"call_id", "stale-call"},
                                    {"input", "text((await tools.exec_command({cmd:\"cat file.py\"})).output)"}}}}).dump() << '\n';
        }
        watcher.set_on_env_changed(nullptr);
        watcher.set_on_activity_changed(nullptr);
        cfg.target = BindingTarget::AUTO;
        cfg.track_antigravity_app = true;
        cfg.track_codex_app = true;
        cfg.track_codex_cli = true;
        cfg.multi_agent_mascots = true;
        ctx.processes.antigravity_app = true;
        ctx.processes.codex_app = true;
        ctx.processes.codex_cli = false;
        ctx.focused_env = std::nullopt;
        watcher.set_environment_context(ctx);
        watcher.set_config(cfg);
        expect(watcher.get_active_env() != EnvKind::CODEX_CLI,
               "stopped Codex CLI with abandoned READING tool call must not hijack unfocused AUTO mode");
        expect(watcher.get_display_activity() == PetState::IDLE,
               "unfocused running apps must stay IDLE instead of showing stale CLI READING");
        expect(watcher.get_secondary_env() == EnvKind::CODEX_APP &&
               watcher.get_secondary_display_activity() == PetState::IDLE,
               "Codex companion must stay on idle Codex App, not stale Codex CLI");

        // Verify per-source manual directory overrides for all 4 environments (including split Codex App/CLI).
        const fs::path custom_codex_app = root / "custom_codex_app";
        const fs::path custom_codex_cli = root / "custom_codex_cli";
        const fs::path custom_agy_app = root / "custom_agy_app";
        const fs::path custom_agy_cli = root / "custom_agy_cli";
        fs::create_directories(custom_codex_app / "sessions/2026/12/19");
        fs::create_directories(custom_codex_cli / "sessions/2026/12/19");
        fs::create_directories(custom_agy_app / "brain/ca/.system_generated/logs");
        fs::create_directories(custom_agy_cli / "brain/cc/.system_generated/logs");
        {
            std::ofstream f(custom_codex_app / "sessions/2026/12/19/rollout-capp.jsonl");
            f << json({{"timestamp", iso_now()}, {"type", "session_meta"},
                       {"payload", {{"id", "capp-id"}, {"source", "vscode"}, {"originator", "Codex Desktop"}, {"cwd", "/ws/a"}}}}).dump() << '\n';
            f << json({{"timestamp", iso_now()}, {"type", "turn_context"}, {"payload", {{"model", "gpt-6.1-sol"}}}}).dump() << '\n';
            f << json({{"timestamp", iso_now()}, {"type", "event_msg"}, {"payload", {{"type", "task_started"}}}}).dump() << '\n';
        }
        {
            std::ofstream f(custom_codex_cli / "sessions/2026/12/19/rollout-ccli.jsonl");
            f << json({{"timestamp", iso_now()}, {"type", "session_meta"},
                       {"payload", {{"id", "ccli-id"}, {"source", "cli"}, {"originator", "codex-tui"}, {"cwd", "/ws/b"}}}}).dump() << '\n';
            f << json({{"timestamp", iso_now()}, {"type", "turn_context"}, {"payload", {{"model", "gpt-6.2-sol"}}}}).dump() << '\n';
            f << json({{"timestamp", iso_now()}, {"type", "event_msg"}, {"payload", {{"type", "task_started"}}}}).dump() << '\n';
        }
        {
            std::ofstream f(custom_agy_app / "brain/ca/.system_generated/logs/transcript.jsonl");
            f << json({{"step_index", 0}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"},
                       {"created_at", iso_now()}, {"model", "gemini-4-neon-high"}}).dump() << '\n';
        }
        {
            std::ofstream f(custom_agy_cli / "brain/cc/.system_generated/logs/transcript.jsonl");
            f << json({{"step_index", 0}, {"source", "MODEL"}, {"type", "PLANNER_RESPONSE"}, {"status", "DONE"},
                       {"created_at", iso_now()}, {"model", "gemini-4-carbon-high"}}).dump() << '\n';
        }
        cfg.track_antigravity_cli = true;
        cfg.set_source_dir(EnvKind::CODEX_APP, custom_codex_app.string());
        cfg.set_source_dir(EnvKind::CODEX_CLI, custom_codex_cli.string());
        cfg.set_source_dir(EnvKind::ANTIGRAVITY_APP, custom_agy_app.string());
        cfg.set_source_dir(EnvKind::ANTIGRAVITY_CLI, custom_agy_cli.string());
        watcher.set_config(cfg);
        expect(watcher.get_source_dir(EnvKind::CODEX_APP) == fs::absolute(custom_codex_app).string(), "custom codex app dir");
        expect(watcher.get_source_dir(EnvKind::CODEX_CLI) == fs::absolute(custom_codex_cli).string(), "custom codex cli dir");
        expect(watcher.get_source_dir(EnvKind::ANTIGRAVITY_APP) == custom_agy_app.string(), "custom agy app dir");
        expect(watcher.get_source_dir(EnvKind::ANTIGRAVITY_CLI) == custom_agy_cli.string(), "custom agy cli dir");
        expect(watcher.environment_session(EnvKind::CODEX_APP).id == "capp-id", "codex app reads custom dir");
        expect(watcher.environment_session(EnvKind::CODEX_CLI).id == "ccli-id", "codex cli reads custom dir");
        expect(watcher.environment_session(EnvKind::ANTIGRAVITY_APP).model == "gemini-4-neon-high", "agy app reads custom dir");
        expect(watcher.environment_session(EnvKind::ANTIGRAVITY_CLI).model == "gemini-4-carbon-high", "agy cli reads custom dir");

        cfg.set_source_dir(EnvKind::CODEX_APP, "");
        cfg.set_source_dir(EnvKind::CODEX_CLI, "");
        cfg.set_source_dir(EnvKind::ANTIGRAVITY_APP, "");
        cfg.set_source_dir(EnvKind::ANTIGRAVITY_CLI, "");
        watcher.set_config(cfg);
        expect(watcher.get_source_dir(EnvKind::CODEX_APP) == fs::absolute(codex_home).string(), "reset codex app dir");
        expect(watcher.get_source_dir(EnvKind::CODEX_CLI) == fs::absolute(codex_home).string(), "reset codex cli dir");
        expect(watcher.get_source_dir(EnvKind::ANTIGRAVITY_APP) == agy_app.string(), "reset agy app dir");
        expect(watcher.get_source_dir(EnvKind::ANTIGRAVITY_CLI) == agy_cli.string(), "reset agy cli dir");

        // Regression: when Codex closes while Antigravity remains running, active_env and character
        // must switch to Antigravity's model even if Codex was focused or had a pinned session ID.
        cfg.target = BindingTarget::AUTO;
        cfg.track_antigravity_app = true;
        cfg.track_codex_app = true;
        cfg.codex_session_id = "app-session";
        cfg.multi_agent_mascots = true;
        ctx.processes.antigravity_app = true;
        ctx.processes.codex_app = true;
        ctx.focused_env = EnvKind::CODEX_APP;
        watcher.set_environment_context(ctx);
        watcher.set_config(cfg);
        expect(watcher.get_active_env() == EnvKind::CODEX_APP, "Codex should be active while both run and Codex is focused");
        expect(watcher.get_secondary_env() == EnvKind::ANTIGRAVITY_APP, "Antigravity should be secondary while both run");
        expect(watcher.get_current_character() == "6.2-sol", "Codex character should be active before Codex closes");

        // Now close Codex while Antigravity remains open (even with stale focused_env/pinned session)
        ctx.processes.codex_app = false;
        ctx.processes.codex_cli = false;
        watcher.set_environment_context(ctx);
        watcher.poll();
        expect(watcher.get_active_env() == EnvKind::ANTIGRAVITY_APP,
               "closing Codex while Antigravity stays open must switch active_env to Antigravity");
        expect(!watcher.get_secondary_env().has_value(),
               "closing Codex must clear secondary_env");
        expect(watcher.get_current_character() == "4-neon",
               "closing Codex must switch character to Antigravity's selected model");
        cfg.codex_session_id.clear();

        // Regression: when ALL tracked agents close (e.g. during auto-close countdown),
        // active_env and character must stay frozen instead of frantically jumping to
        // whichever dead environment has a newer session timestamp or stale focused_env.
        {
            std::ofstream f(codex_home / "sessions/2026/12/01/rollout-app.jsonl", std::ios::app);
            f << json({{"timestamp", "2099-12-31T23:59:59Z"}, {"type", "turn_context"},
                       {"payload", {{"model", "gpt-6.2-sol"}}}}).dump() << '\n';
        }
        int exit_env_switches = 0;
        int exit_model_switches = 0;
        watcher.set_on_env_changed([&](EnvKind) { ++exit_env_switches; });
        watcher.set_on_model_changed([&](const std::string&, const std::string&, const std::string&) {
            ++exit_model_switches;
        });
        ctx.processes.antigravity_app = false;
        ctx.processes.antigravity_cli = false;
        ctx.processes.codex_app = false;
        ctx.processes.codex_cli = false;
        ctx.focused_env = EnvKind::CODEX_APP; // stale focus on closing
        watcher.set_environment_context(ctx);
        watcher.poll();
        watcher.poll();
        expect(watcher.get_active_env() == EnvKind::ANTIGRAVITY_APP,
               "closing all agents must keep active_env frozen instead of jumping to dead Codex");
        expect(watcher.get_current_character() == "4-neon",
               "closing all agents must keep current character frozen without switching girls");
        expect(!watcher.get_secondary_env().has_value(),
               "closing all agents must keep secondary_env empty");
        expect(exit_env_switches == 0 && exit_model_switches == 0,
               "closing all agents must not fire frantic env/model switch callbacks");

        // Once a real agent starts again later, watcher immediately resumes switching to it.
        ctx.processes.codex_app = true;
        ctx.focused_env = EnvKind::CODEX_APP;
        watcher.set_environment_context(ctx);
        watcher.poll();
        expect(watcher.get_active_env() == EnvKind::CODEX_APP,
               "launching Codex after all agents exited must resume tracking Codex");
        expect(watcher.get_current_character() == "6.2-sol",
               "launching Codex after idle freeze must switch character to 6.2-sol");

        // Claude Code CLI tracking + Opus 5.6 / Sonnet 5.6 -> 5.5 sprites + dual-mascot pairing
        const fs::path claude_home = root / "claude";
        fs::create_directories(claude_home / "projects/-ws-cc");
        {
            std::ofstream f(claude_home / "projects/-ws-cc/cc-1.jsonl");
            f << json({{"type", "assistant"}, {"sessionId", "cc-1"}, {"cwd", "/ws/cc"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "assistant"}, {"model", "claude-opus-5-6"}, {"stop_reason", "end_turn"},
                                    {"content", json::array({{{"type", "text"}, {"text", "ready"}}})}}}}).dump() << '\n';
        }
        cfg.claude_cli_home = claude_home.string();
        cfg.track_claude_cli = true;
        cfg.track_codex_app = true;
        cfg.track_antigravity_app = true;
        cfg.target = BindingTarget::AUTO;
        cfg.multi_agent_mascots = true;
        ctx.processes.antigravity_app = false;
        ctx.processes.codex_app = true;
        ctx.processes.claude_cli = true;
        ctx.focused_env = EnvKind::CLAUDE_CLI;
        watcher.set_environment_context(ctx);
        watcher.set_config(cfg);
        expect(watcher.get_active_env() == EnvKind::CLAUDE_CLI, "focus must select CLAUDE_CLI");
        expect(watcher.get_current_raw_model() == "claude-opus-5-6", "CLAUDE_CLI raw model must be claude-opus-5-6");
        expect(watcher.get_current_character() == "claude-5.6-opus", "claude-opus-5-6 must use claude-5.6-opus sprite");
        expect(watcher.get_secondary_env() == EnvKind::CODEX_APP, "Codex App must pair as secondary alongside Claude CLI");
        expect(watcher.get_rate_limits_for(EnvKind::CLAUDE_CLI).value("source", "") == "claude", "Claude rate limits source");

        watcher.set_forced_character_for(EnvKind::CLAUDE_CLI, "claude-5.5-sonnet");
        expect(watcher.get_character_for(EnvKind::CLAUDE_CLI) == "claude-5.5-sonnet", "forced Claude override must apply");
        expect(watcher.get_character_for(EnvKind::CODEX_APP) == "6.2-sol", "forced Claude override must not touch Codex");
        watcher.set_forced_character_for(EnvKind::CLAUDE_CLI, std::nullopt);
        expect(watcher.get_character_for(EnvKind::CLAUDE_CLI) == "claude-5.6-opus", "clearing Claude override restores opus 5.6 sprite");

        // Switch model in Claude transcript to Sonnet 5.6
        {
            std::ofstream f(claude_home / "projects/-ws-cc/cc-1.jsonl", std::ios::app);
            f << json({{"type", "assistant"}, {"sessionId", "cc-1"}, {"cwd", "/ws/cc"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "assistant"}, {"model", "claude-sonnet-5-6"}, {"stop_reason", "end_turn"},
                                    {"content", json::array({{{"type", "text"}, {"text", "switched"}}})}}}}).dump() << '\n';
        }
        watcher.poll();
        expect(watcher.get_current_raw_model() == "claude-sonnet-5-6", "CLAUDE_CLI raw model must switch to claude-sonnet-5-6");
        expect(watcher.get_current_character() == "claude-5.6-sonnet", "claude-sonnet-5-6 must use claude-5.6-sonnet sprite");

        // Switch model in Claude transcript to Fable 5.2 and Haiku 5.5
        {
            std::ofstream f(claude_home / "projects/-ws-cc/cc-1.jsonl", std::ios::app);
            f << json({{"type", "assistant"}, {"sessionId", "cc-1"}, {"cwd", "/ws/cc"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "assistant"}, {"model", "claude-fable-5-2"}, {"stop_reason", "end_turn"},
                                    {"content", json::array({{{"type", "text"}, {"text", "fable"}}})}}}}).dump() << '\n';
        }
        watcher.poll();
        expect(watcher.get_current_character() == "claude-5.2-fable", "claude-fable-5-2 must use claude-5.2-fable sprite");
        {
            std::ofstream f(claude_home / "projects/-ws-cc/cc-1.jsonl", std::ios::app);
            f << json({{"type", "assistant"}, {"sessionId", "cc-1"}, {"cwd", "/ws/cc"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "assistant"}, {"model", "claude-haiku-5-5"}, {"stop_reason", "end_turn"},
                                    {"content", json::array({{{"type", "text"}, {"text", "haiku"}}})}}}}).dump() << '\n';
        }
        watcher.poll();
        expect(watcher.get_current_character() == "claude-5.5-haiku", "claude-haiku-5-5 must use claude-5.5-haiku sprite");

        // Claude Code rate limits via statusLine cache file (no API key required)
        {
            const long long future_5h = static_cast<long long>(std::time(nullptr)) + 7200;
            std::ofstream(claude_home / "aigirl-rate-limits.json") << json({
                {"rate_limits", {
                    {"five_hour", {{"used_percentage", 18.0}, {"resets_at", future_5h}}}
                }}
            }).dump() << '\n';
            watcher.refresh_claude_limits();
            const auto cl_rl = watcher.get_rate_limits_for(EnvKind::CLAUDE_CLI);
            expect(cl_rl.value("source", "") == "claude", "Claude rate limits source");
            expect(cl_rl.value("usage_status", "") == "available", "Claude limits cache must become available");
            expect(std::abs(cl_rl["primary"]["remaining_percent"].get<double>() - 82.0) < 0.01, "Claude 5h remaining must be 82%");
        }

        // Triple-agent companion mode: Antigravity + Codex + Claude Code CLI simultaneously
        cfg.track_antigravity_app = true;
        cfg.track_antigravity_cli = true;
        cfg.track_codex_app = true;
        cfg.track_claude_cli = true;
        cfg.target = BindingTarget::AUTO;
        cfg.multi_agent_mascots = true;
        ctx.processes.antigravity_app = true;
        ctx.processes.antigravity_cli = true;
        ctx.processes.codex_app = true;
        ctx.processes.claude_cli = true;
        ctx.focused_env = EnvKind::ANTIGRAVITY_APP;
        watcher.set_environment_context(ctx);
        watcher.set_config(cfg);
        expect(watcher.get_active_env() == EnvKind::ANTIGRAVITY_APP, "focus must select ANTIGRAVITY_APP in triple mode");
        {
            const auto secs = watcher.get_secondary_envs();
            expect(secs.size() == 2, "triple mode must keep both Codex and Claude as companions when Antigravity is active");
            const bool has_codex = std::find(secs.begin(), secs.end(), EnvKind::CODEX_APP) != secs.end();
            const bool has_claude = std::find(secs.begin(), secs.end(), EnvKind::CLAUDE_CLI) != secs.end();
            expect(has_codex && has_claude, "triple mode companions must be Codex and Claude");
        }

        // Switching focus to Claude must keep both Antigravity (deduped to 1) and Codex as companions
        ctx.focused_env = EnvKind::CLAUDE_CLI;
        watcher.set_environment_context(ctx);
        watcher.poll();
        expect(watcher.get_active_env() == EnvKind::CLAUDE_CLI, "focus must select CLAUDE_CLI in triple mode");
        {
            const auto secs = watcher.get_secondary_envs();
            expect(secs.size() == 2, "triple mode must deduplicate Antigravity App/CLI into one companion slot");
            const bool has_agy = std::any_of(secs.begin(), secs.end(), aigirl::is_antigravity_env);
            const bool has_codex = std::any_of(secs.begin(), secs.end(), aigirl::is_codex_env);
            expect(has_agy && has_codex, "companions alongside Claude must be Antigravity and Codex");
        }

        // Companion completion callback must fire for Claude even when Antigravity is active and Codex is also running
        std::vector<EnvKind> completed_companions;
        watcher.set_on_companion_completed([&](EnvKind env) { completed_companions.push_back(env); });
        ctx.focused_env = EnvKind::ANTIGRAVITY_APP;
        watcher.set_environment_context(ctx);
        watcher.poll();
        {
            std::ofstream f(claude_home / "projects/-ws-cc/cc-1.jsonl", std::ios::app);
            f << json({{"type", "user"}, {"sessionId", "cc-1"}, {"cwd", "/ws/cc"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "user"}, {"content", "run"}}}}).dump() << '\n';
        }
        watcher.poll();
        {
            std::ofstream f(claude_home / "projects/-ws-cc/cc-1.jsonl", std::ios::app);
            f << json({{"type", "assistant"}, {"sessionId", "cc-1"}, {"cwd", "/ws/cc"},
                       {"timestamp", iso_now()},
                       {"message", {{"role", "assistant"}, {"model", "claude-sonnet-5-6"}, {"stop_reason", "end_turn"},
                                    {"content", json::array({{{"type", "text"}, {"text", "done"}}})}}}}).dump() << '\n';
        }
        watcher.poll();
        expect(std::find(completed_companions.begin(), completed_companions.end(), EnvKind::CLAUDE_CLI) != completed_companions.end(),
               "on_companion_completed must fire for Claude CLI in triple-agent mode");
        watcher.set_on_companion_completed({});

        // Disabling multi-agent mode clears all companions
        cfg.multi_agent_mascots = false;
        watcher.set_config(cfg);
        expect(watcher.get_secondary_envs().empty(), "single mode must clear all companion envs");

        // Re-enabling with Claude closed yields 1 companion (Codex)
        cfg.multi_agent_mascots = true;
        ctx.processes.claude_cli = false;
        watcher.set_environment_context(ctx);
        watcher.set_config(cfg);
        expect(watcher.get_secondary_envs().size() == 1 && aigirl::is_codex_env(watcher.get_secondary_envs().front()),
               "closing Claude in triple mode must leave Codex as sole companion");

        fs::remove_all(root);
        std::cout << "Unified multi-environment watcher checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        fs::remove_all(root);
        std::cerr << e.what() << '\n';
        return 1;
    }
}
