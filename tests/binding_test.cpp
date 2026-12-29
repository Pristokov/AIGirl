#include "binding.hpp"
#include "characters/catalog.hpp"
#include "state.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

static void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    char pattern[] = "/tmp/aigirl-binding-XXXXXX";
    char* dir = mkdtemp(pattern);
    if (!dir) return 1;
    const fs::path root(dir);

    try {
        unsetenv("AIGIRL_NO_CONFIG");
        const auto cfg_path = root / "config.json";
        setenv("AIGIRL_CONFIG_FILE", cfg_path.c_str(), 1);

        const aigirl::AppConfig defaults;
        expect(defaults.limits_visibility == aigirl::LimitsVisibility::HIDDEN, "default limits_visibility must be HIDDEN");
        expect(!defaults.multi_agent_mascots, "default multi_agent_mascots must be false");
        expect(defaults.watch_environment, "default watch_environment must be true");
        expect(defaults.wander_enabled && defaults.sound_enabled && defaults.layer_overlay &&
               defaults.show_welcome_on_start && defaults.auto_check_updates, "default behavior flags mismatch");

        aigirl::AppConfig cfg;
        cfg.target = aigirl::BindingTarget::BOUND_WINDOW;
        cfg.window.address = "0x1234";
        cfg.window.wm_class = "antigravity";
        cfg.window.initial_class = "antigravity";
        cfg.window.title_hint = "AIGirl";
        cfg.window.target_env = aigirl::EnvKind::ANTIGRAVITY_APP;
        cfg.window.workspace_path = "/home/user/AIGirl";
        cfg.follow_bound_monitor = false;
        cfg.limits_visibility = aigirl::LimitsVisibility::ALWAYS;
        cfg.wander_enabled = false;
        cfg.sound_enabled = false;
        cfg.layer_overlay = false;
        cfg.multi_agent_mascots = false;
        cfg.display_monitor = "HDMI-A-1";
        cfg.last_seen_version = "v0.1.0-OB";
        cfg.mascot_pos_x = 312.5;
        cfg.mascot_pos_y = 640.0;
        cfg.manual_character_antigravity = "4-neon";
        cfg.manual_character_codex = "6.3-astra";
        cfg.manual_character_claude = "claude-5.5-opus";
        cfg.manual_character_deepseek = "deepseek-v4-pro";
        cfg.track_antigravity_app = true;
        cfg.track_antigravity_cli = false;
        cfg.track_codex_app = false;
        cfg.track_codex_cli = false;
        cfg.track_claude_cli = false;
        cfg.track_deepseek_harness = false;
        cfg.codex_app_home = "/custom/codex-app";
        cfg.codex_cli_home = "/custom/codex-cli";
        cfg.antigravity_app_home = "/custom/agy-app";
        cfg.antigravity_cli_home = "/custom/agy-cli";
        cfg.claude_cli_home = "/custom/claude-cli";
        cfg.deepseek_harness_home = "/custom/dsh";
        cfg.show_welcome_on_start = false;
        cfg.class_mappings["unity"] = aigirl::EnvKind::CODEX_CLI;

        expect(aigirl::save_config(cfg), "save_config failed");
        const auto loaded = aigirl::load_config();
        expect(loaded.target == aigirl::BindingTarget::BOUND_WINDOW, "target mismatch");
        expect(loaded.window.address == "0x1234", "window address mismatch");
        expect(loaded.window.wm_class == "antigravity", "window class mismatch");
        expect(loaded.window.target_env == aigirl::EnvKind::ANTIGRAVITY_APP, "window target_env mismatch");
        expect(loaded.window.workspace_path == "/home/user/AIGirl", "workspace mismatch");
        expect(!loaded.follow_bound_monitor, "follow_bound_monitor mismatch");
        expect(loaded.limits_visibility == aigirl::LimitsVisibility::ALWAYS, "limits_visibility mismatch");
        expect(!loaded.wander_enabled && !loaded.sound_enabled && !loaded.layer_overlay && !loaded.multi_agent_mascots, "flags mismatch");
        expect(loaded.display_monitor == "HDMI-A-1", "display_monitor mismatch");
        expect(loaded.last_seen_version == "v0.1.0-OB", "last_seen_version mismatch");
        expect(loaded.mascot_pos_x && *loaded.mascot_pos_x == 312.5 &&
               loaded.mascot_pos_y && *loaded.mascot_pos_y == 640.0, "mascot position persistence mismatch");
        expect(loaded.manual_character_antigravity == "4-neon", "manual_character_antigravity mismatch");
        expect(loaded.manual_character_codex == "6.3-astra", "manual_character_codex mismatch");
        expect(loaded.manual_character_claude == "claude-5.5-opus", "manual_character_claude mismatch");
        expect(loaded.manual_character_deepseek == "deepseek-v4-pro", "manual_character_deepseek mismatch");
        expect(loaded.track_antigravity_app && !loaded.track_antigravity_cli, "antigravity tracking flags mismatch");
        expect(!loaded.track_codex_app && !loaded.track_codex_cli, "codex tracking flags mismatch");
        expect(!loaded.track_claude_cli, "claude tracking flag mismatch");
        expect(!loaded.track_deepseek_harness, "deepseek tracking flag mismatch");
        expect(loaded.source_dir(aigirl::EnvKind::CODEX_APP) == "/custom/codex-app" &&
               loaded.source_dir(aigirl::EnvKind::CODEX_CLI) == "/custom/codex-cli" &&
               loaded.source_dir(aigirl::EnvKind::ANTIGRAVITY_APP) == "/custom/agy-app" &&
               loaded.source_dir(aigirl::EnvKind::ANTIGRAVITY_CLI) == "/custom/agy-cli" &&
               loaded.source_dir(aigirl::EnvKind::CLAUDE_CLI) == "/custom/claude-cli" &&
               loaded.source_dir(aigirl::EnvKind::DEEPSEEK_HARNESS) == "/custom/dsh",
               "manual source directories mismatch");
        expect(!loaded.show_welcome_on_start, "show_welcome_on_start mismatch");
        expect(loaded.any_antigravity_enabled() && !loaded.any_codex_enabled() &&
               !loaded.any_claude_enabled() && !loaded.any_deepseek_enabled(),
               "provider helper mismatch");
        expect(aigirl::string_to_env_kind("claude-code") == aigirl::EnvKind::CLAUDE_CLI, "string_to_env_kind claude-code");
        expect(aigirl::string_to_env_kind("dsh") == aigirl::EnvKind::DEEPSEEK_HARNESS, "string_to_env_kind dsh");
        expect(aigirl::string_to_binding_target("claude-cli") == aigirl::BindingTarget::CLAUDE_CLI, "string_to_binding_target claude-cli");
        expect(aigirl::string_to_binding_target("deepseek-harness") == aigirl::BindingTarget::DEEPSEEK_HARNESS, "string_to_binding_target deepseek-harness");
        expect(loaded.is_env_enabled(aigirl::EnvKind::ANTIGRAVITY_APP), "is_env_enabled(agy_app)");
        expect(!loaded.is_env_enabled(aigirl::EnvKind::ANTIGRAVITY_CLI), "!is_env_enabled(agy_cli)");
        expect(!loaded.is_env_enabled(aigirl::EnvKind::CODEX_APP), "!is_env_enabled(codex_app)");
        expect(loaded.class_mappings.at("unity") == aigirl::EnvKind::CODEX_CLI, "class_mapping mismatch");

        expect(aigirl::infer_env_from_class("antigravity") == aigirl::EnvKind::ANTIGRAVITY_APP, "infer antigravity");
        expect(aigirl::infer_env_from_class("ChatGPT") == aigirl::EnvKind::CODEX_APP, "infer ChatGPT");
        expect(aigirl::infer_env_from_class("DeepSeek Harness") == aigirl::EnvKind::DEEPSEEK_HARNESS, "infer DeepSeek Harness");
        expect(aigirl::infer_env_from_class("com.openai.chat") == aigirl::EnvKind::CODEX_APP, "infer macOS com.openai.chat");
        expect(aigirl::infer_env_from_class("com.openai.codex") == aigirl::EnvKind::CODEX_APP, "infer macOS com.openai.codex");
        expect(aigirl::infer_env_from_class("com.microsoft.VSCode", "Antigravity Project") == aigirl::EnvKind::ANTIGRAVITY_APP, "infer macOS VSCode Antigravity");
        expect(aigirl::infer_env_from_class("code", "Codex Workspace") == aigirl::EnvKind::CODEX_APP, "infer vscode codex");
        expect(aigirl::is_terminal_class("kitty") && aigirl::is_terminal_class("Alacritty") &&
               aigirl::is_terminal_class("com.apple.Terminal") && aigirl::is_terminal_class("com.googlecode.iterm2") &&
               aigirl::is_terminal_class("dev.warp.warp-stable"), "terminal class check");

        const auto sprites = root / "sprites";
        setenv("AIGIRL_SPRITES_DIR", sprites.c_str(), 1);
        const std::vector<std::string> models = {
            "4-hydrogen", "4-carbon", "4-neon", "4-helium",
            "claude-5.6-opus", "claude-5.6-sonnet", "claude-5.5-opus", "claude-5.5-sonnet",
            "claude-5.5-haiku", "claude-5.2-fable",
            "deepseek-v4-pro", "deepseek-v4.1-flash-1214",
            "5.6-luna", "5.6-sol", "5.6-terra",
            "6-astra", "6-luna", "6-sol", "6.1-sol", "6.1-terra", "6.2-astra", "6.2-sol", "6.3-astra"
        };
        for (const auto& m : models) {
            fs::create_directories(sprites / m);
            std::ofstream(sprites / m / "idle_1.png") << "fixture";
        }

        expect(aigirl::available_characters().size() == models.size(), "catalog size mismatch");
        const auto infos = aigirl::list_character_infos();
        expect(infos.size() == models.size(), "character info catalog size mismatch");
        const auto check_family = [&](aigirl::ModelFamily family, size_t offset, size_t count) {
            for (size_t i = offset; i < offset + count; ++i) {
                expect(infos[i].family == family, ("unexpected model family for " + infos[i].key).c_str());
            }
        };
        check_family(aigirl::ModelFamily::Gemini, 0, 4);
        check_family(aigirl::ModelFamily::Gpt, 4, 11);
        check_family(aigirl::ModelFamily::Claude, 15, 6);
        check_family(aigirl::ModelFamily::DeepSeek, 21, 2);
        const auto agy_info = aigirl::get_character_info("4-hydrogen");
        expect(agy_info.provider == "Antigravity" && agy_info.is_antigravity &&
               agy_info.title == "4 Hydrogen", "get_character_info(4-hydrogen) mismatch");
        const auto helium_info = aigirl::get_character_info("4-helium");
        expect(helium_info.provider == "Antigravity" && helium_info.is_antigravity &&
               helium_info.title == "4 Helium", "get_character_info(4-helium) mismatch");
        const auto codex_info = aigirl::get_character_info("6.2-sol");
        expect(codex_info.provider == "Codex" && !codex_info.is_antigravity &&
               codex_info.title == "GPT-6.2 Sol", "get_character_info(6.2-sol) mismatch");
        expect(aigirl::character_display_name("4-neon") == "4 Neon", "Gemini display name");
        expect(aigirl::character_display_name("claude-5.5-opus") == "Opus 5.5", "Claude display name");
        expect(aigirl::character_for_model("gemini-4-hydrogen-xhigh", aigirl::EnvKind::ANTIGRAVITY_APP) == "4-hydrogen", "4-hydrogen model match");
        expect(aigirl::character_for_model("Gemini 4 Hydrogen (XHigh)", aigirl::EnvKind::ANTIGRAVITY_CLI) == "4-hydrogen", "4-hydrogen label match");
        expect(aigirl::character_for_model("google/gemini-4-neon-xhigh", aigirl::EnvKind::ANTIGRAVITY_APP) == "4-neon", "4-neon model match");
        expect(aigirl::character_for_model("Gemini Neon (High)", aigirl::EnvKind::ANTIGRAVITY_APP) == "4-neon", "neon short label match");
        expect(aigirl::character_for_model("gemini-neon-high", aigirl::EnvKind::ANTIGRAVITY_APP) == "4-neon", "neon versionless model match");
        expect(aigirl::character_for_model("Gemini 4 Carbon (High)", aigirl::EnvKind::ANTIGRAVITY_CLI) == "4-carbon", "4-carbon label match");
        expect(aigirl::character_for_model("Gemini Carbon (Medium)", aigirl::EnvKind::ANTIGRAVITY_APP) == "4-carbon", "carbon short label match");
        expect(aigirl::character_for_model("gemini-4-helium-xhigh", aigirl::EnvKind::ANTIGRAVITY_APP) == "4-helium", "4-helium model match");
        expect(aigirl::character_for_model("google/gemini-4-helium-low", aigirl::EnvKind::ANTIGRAVITY_APP) == "4-helium", "4-helium provider model match");
        expect(aigirl::character_for_model("Gemini 4 Helium (XHigh)", aigirl::EnvKind::ANTIGRAVITY_CLI) == "4-helium", "4-helium label match");
        expect(aigirl::character_for_model("Gemini Helium (XHigh)", aigirl::EnvKind::ANTIGRAVITY_APP) == "4-helium", "helium short label match");
        expect(aigirl::character_for_model("Gemini Helium (High)", aigirl::EnvKind::ANTIGRAVITY_APP) == "4-helium", "helium high short label match");
        expect(aigirl::character_for_model("anthropic/claude-5.5-opus", aigirl::EnvKind::ANTIGRAVITY_APP) == "claude-5.5-opus", "Opus model match");
        expect(aigirl::character_for_model("claude-opus-5-5-high", aigirl::EnvKind::ANTIGRAVITY_APP) == "claude-5.5-opus", "Opus 5-5 high model match");
        expect(aigirl::character_for_model("Claude Opus 5.5 (High)", aigirl::EnvKind::ANTIGRAVITY_APP) == "claude-5.5-opus", "Opus 5.5 label match");
        expect(aigirl::character_for_model("Claude Opus 5.5 (Thinking)", aigirl::EnvKind::ANTIGRAVITY_APP) == "claude-5.5-opus", "Opus 5.5 thinking label match");
        expect(aigirl::character_for_model("Opus 5.5", aigirl::EnvKind::ANTIGRAVITY_CLI) == "claude-5.5-opus", "Short Opus 5.5 label match");
        expect(aigirl::character_for_model("Claude 5.5 Sonnet", aigirl::EnvKind::ANTIGRAVITY_CLI) == "claude-5.5-sonnet", "Sonnet label match");
        expect(aigirl::character_for_model("claude-sonnet-5-5-high", aigirl::EnvKind::ANTIGRAVITY_APP) == "claude-5.5-sonnet", "Sonnet 5-5 high model match");
        expect(aigirl::character_for_model("Claude Sonnet 5.5 (High)", aigirl::EnvKind::ANTIGRAVITY_APP) == "claude-5.5-sonnet", "Sonnet 5.5 label match");
        expect(aigirl::character_for_model("claude-sonnet-5-5-20261101", aigirl::EnvKind::ANTIGRAVITY_APP) == "claude-5.5-sonnet", "Dated Sonnet 5-5 model match");
        expect(aigirl::character_for_model("Sonnet 5.5", aigirl::EnvKind::ANTIGRAVITY_CLI) == "claude-5.5-sonnet", "Short Sonnet 5.5 label match");
        expect(aigirl::character_for_model("claude-opus-5-6", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.6-opus", "Opus 5.6 matches own sprite");
        expect(aigirl::character_for_model("claude-opus-5-6[1m]", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.6-opus", "Opus 5.6 1m matches own sprite");
        expect(aigirl::character_for_model("Opus 5.6", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.6-opus", "Opus 5.6 label matches own sprite");
        expect(aigirl::character_for_model("opus", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.6-opus", "opus alias prefers 5.6 sprite");
        expect(aigirl::character_for_model("claude-sonnet-5-6", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.6-sonnet", "Sonnet 5.6 matches own sprite");
        expect(aigirl::character_for_model("Sonnet 5.6", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.6-sonnet", "Sonnet 5.6 label matches own sprite");
        expect(aigirl::character_for_model("sonnet", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.6-sonnet", "sonnet alias prefers 5.6 sprite");
        expect(aigirl::character_for_model("claude-haiku-5-5", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.5-haiku", "Haiku 5.5 model match");
        expect(aigirl::character_for_model("claude-haiku-5-5-20261007", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.5-haiku", "Dated Haiku 5.5 match");
        expect(aigirl::character_for_model("Haiku 5.5", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.5-haiku", "Haiku 5.5 label match");
        expect(aigirl::character_for_model("haiku", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.5-haiku", "haiku alias match");
        expect(aigirl::character_for_model("claude-fable-5-2", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.2-fable", "Fable 5.2 model match");
        expect(aigirl::character_for_model("claude-fable-5-2[1m]", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.2-fable", "Fable 5.2 1m match");
        expect(aigirl::character_for_model("Claude Fable 5.2 (High)", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.2-fable", "Fable 5.2 label match");
        expect(aigirl::character_for_model("fable", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.2-fable", "fable alias match");
        expect(aigirl::character_for_model("unknown-model", aigirl::EnvKind::CLAUDE_CLI) == "claude-5.6-sonnet", "claude fallback uses sonnet 5.6 sprite");
        expect(aigirl::character_display_name("claude-5.6-opus") == "Opus 5.6", "Opus 5.6 display name");
        expect(aigirl::character_display_name("claude-5.6-sonnet") == "Sonnet 5.6", "Sonnet 5.6 display name");
        expect(aigirl::character_display_name("claude-5.5-haiku") == "Haiku 5.5", "Haiku 5.5 display name");
        expect(aigirl::character_display_name("claude-5.2-fable") == "Fable 5.2", "Fable 5.2 display name");
        expect(aigirl::character_display_name("deepseek-v4-pro") == "DeepSeek V4 Pro", "DeepSeek V4 Pro display name");
        expect(aigirl::character_display_name("deepseek-v4.1-flash-1214") == "DeepSeek V4.1 Flash 1214", "DeepSeek V4.1 Flash 1214 display name");
        expect(aigirl::get_character_info("deepseek-v4-pro").provider == "DeepSeek", "DeepSeek provider label");
        expect(aigirl::character_for_model("deepseek-v4-pro", aigirl::EnvKind::CODEX_CLI) == "deepseek-v4-pro", "DeepSeek V4 Pro match");
        expect(aigirl::character_for_model("deepseek/deepseek-v4-pro", aigirl::EnvKind::CODEX_CLI) == "deepseek-v4-pro", "DeepSeek provider prefix match");
        expect(aigirl::character_for_model("DeepSeek V4 Pro", aigirl::EnvKind::CODEX_CLI) == "deepseek-v4-pro", "DeepSeek V4 Pro label match");
        expect(aigirl::character_for_model("deepseek-v4-pro-0813", aigirl::EnvKind::CODEX_CLI) == "deepseek-v4-pro", "Dated DeepSeek V4 Pro match");
        expect(aigirl::character_for_model("deepseek-v4.1-flash-1214", aigirl::EnvKind::CODEX_CLI) == "deepseek-v4.1-flash-1214", "DeepSeek V4.1 Flash 1214 match");
        expect(aigirl::character_for_model("deepseek-v4-1-flash-1214", aigirl::EnvKind::CODEX_CLI) == "deepseek-v4.1-flash-1214", "Hyphenated DeepSeek V4.1 Flash 1214 match");
        expect(aigirl::character_for_model("DeepSeek V4.1 Flash 1214", aigirl::EnvKind::CODEX_CLI) == "deepseek-v4.1-flash-1214", "DeepSeek V4.1 Flash 1214 label match");
        expect(aigirl::character_for_model("deepseek-v4.1-flash", aigirl::EnvKind::CODEX_CLI) == "deepseek-v4.1-flash-1214", "DeepSeek flash fallback match");
        expect(aigirl::character_for_model("deepseek", aigirl::EnvKind::CODEX_CLI) == "deepseek-v4-pro", "DeepSeek family fallback match");
        expect(aigirl::character_for_model("gpt-6.3-astra", aigirl::EnvKind::CODEX_APP) == "6.3-astra", "Astra 6.3 model match");
        expect(aigirl::character_for_model("gpt-6.2-astra", aigirl::EnvKind::CODEX_APP) == "6.2-astra", "codex 6.2-astra match");
        expect(aigirl::character_for_model("openai/gpt-6.1-terra", aigirl::EnvKind::CODEX_CLI) == "6.1-terra", "codex 6.1-terra match");
        expect(aigirl::character_for_model("unknown-model", aigirl::EnvKind::CODEX_APP) == "6.1-sol", "codex fallback");
        expect(aigirl::character_for_model("unknown-model", aigirl::EnvKind::ANTIGRAVITY_APP) == "4-hydrogen", "agy fallback");

        // Regression: null/mistyped fields in config.json must not throw, and string_to_state must parse task_complete
        const auto malformed_cfg = aigirl::config_from_json(nlohmann::json{
            {"window", {{"address", nullptr}, {"wm_class", 42}, {"workspace_path", nullptr}}},
            {"track_antigravity_app", nullptr},
            {"wander_enabled", "yes"},
            {"multi_agent_mascots", 123}
        });
        expect(malformed_cfg.track_antigravity_app && malformed_cfg.wander_enabled && !malformed_cfg.multi_agent_mascots &&
               malformed_cfg.watch_environment && malformed_cfg.limits_visibility == aigirl::LimitsVisibility::HIDDEN,
               "mistyped config fields must fall back to defaults without throwing");
        expect(aigirl::string_to_state("task_complete") == aigirl::PetState::TASK_COMPLETE,
               "string_to_state must parse task_complete");

        fs::remove_all(root);
        std::cout << "Binding and unified character catalog checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        fs::remove_all(root);
        std::cerr << e.what() << '\n';
        return 1;
    }
}
