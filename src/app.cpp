// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "app.hpp"
#include "autostart.hpp"
#include "binding.hpp"
#include "desktop_overlay.hpp"
#include "ipc.hpp"
#include "metrics.hpp"
#include "platform.hpp"
#include "terminal_log.hpp"
#include "watcher.hpp"
#include "window.hpp"
#ifdef __APPLE__
#include "platform/macos/macos_overlay.hpp"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <QApplication>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QSocketNotifier>
#include <QTimer>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace aigirl {
AIGirlApp::AIGirlApp(int argc, char** argv) {
    parse_args(argc, argv);
}

void AIGirlApp::parse_args(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];

        if (arg == "--help" || arg == "-h") {
            show_help_ = true;
            return;
        } else if (arg == "--version" || arg == "-V") {
            show_version_ = true;
            return;
        } else if (arg == "--status") {
            opts_.is_client_cmd = true;
            opts_.client_cmd = "status";
        } else if (arg == "--diagnostics") {
            opts_.is_client_cmd = true;
            opts_.client_cmd = "diagnostics";
        } else if (arg == "--session") {
            opts_.is_client_cmd = true;
            opts_.client_cmd = "session";
            if (i + 1 < argc) opts_.cmd_arg = argv[++i];
        } else if (arg == "--windows") {
            opts_.is_client_cmd = true;
            opts_.client_cmd = "windows";
        } else if (arg == "--say") {
            opts_.is_client_cmd = true;
            opts_.client_cmd = "say";
            if (i + 1 < argc) opts_.cmd_arg = argv[++i];
        } else if (arg == "--switch") {
            opts_.is_client_cmd = true;
            opts_.client_cmd = "switch";
            if (i + 1 < argc) opts_.cmd_arg = argv[++i];
        } else if (arg == "--state") {
            opts_.is_client_cmd = true;
            opts_.client_cmd = "state";
            if (i + 1 < argc) opts_.cmd_arg = argv[++i];
        } else if (arg == "--bind") {
            opts_.has_bind_flag = true;
            if (i + 1 < argc) opts_.cmd_arg = argv[++i];
        } else if (arg == "--bind-window") {
            opts_.has_bind_flag = true;
            if (i + 1 < argc) opts_.bind_window = argv[++i];
        } else if (arg == "--env") {
            if (i + 1 < argc) opts_.bind_env = argv[++i];
        } else if (arg == "--workspace") {
            if (i + 1 < argc) opts_.bind_workspace = argv[++i];
        } else if (arg == "--unbind") {
            opts_.is_client_cmd = true;
            opts_.client_cmd = "unbind";
        } else if (arg == "--demo" || arg == "demo") {
            opts_.is_client_cmd = true;
            opts_.client_cmd = "demo";
        } else if (arg == "--thanks" || arg == "thanks" || arg == "спасибо" || arg == "пасиба") {
            opts_.is_client_cmd = true;
            opts_.client_cmd = "state";
            opts_.cmd_arg = "petted";
        } else if (arg == "--quit" || arg == "quit") {
            opts_.is_client_cmd = true;
            opts_.client_cmd = "quit";
        } else if (arg == "--toggle-panel") {
            opts_.toggle_panel = true;
        } else if (arg == "--scale") {
            if (i + 1 >= argc) {
                std::cerr << "Ошибка: --scale требует числовое значение.\n";
                parse_error_ = true;
                return;
            }
            try {
                const std::string raw = argv[++i];
                size_t consumed = 0;
                const float parsed = std::stof(raw, &consumed);
                if (consumed != raw.size() || !std::isfinite(parsed) || parsed <= 0.0f) {
                    throw std::invalid_argument("invalid scale");
                }
                opts_.scale = std::clamp(parsed, 0.55f, 1.65f);
                opts_.scale_override = true;
            } catch (const std::exception&) {
                std::cerr << "Ошибка: некорректное значение --scale (ожидается число от 0.55 до 1.65).\n";
                parse_error_ = true;
                return;
            }
        } else if (arg == "--bottom") {
            opts_.has_layer_flag = true;
            opts_.layer_overlay = false;
        } else if (arg == "--welcome") {
            opts_.open_welcome = true;
        } else if (arg == "--no-welcome") {
            opts_.no_welcome = true;
        } else if (arg == "--just-updated") {
            opts_.just_updated = true;
        } else if (arg == "--watch" || arg == "--watch-codex" || arg == "--watch-agy") {
            opts_.watch_env = true;
        } else if (arg == "--verbose" || arg == "-v" || arg == "--debug" || arg == "--console-log") {
            opts_.log_mode = 1;
        } else if (arg == "--quiet" || arg == "-q") {
            opts_.log_mode = -1;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Ошибка: неизвестный параметр '" << arg << "'. Используйте --help для справки.\n";
            parse_error_ = true;
            return;
        }
    }

    if (opts_.has_bind_flag) {
        opts_.is_client_cmd = true;
        opts_.client_cmd = "bind";
    }
}

void AIGirlApp::print_help() {
    std::cout << "AIGirl (C++20) — Unified AI Desktop Companion (Antigravity + Codex + Claude Code + IDE Binding)\n\n"
              << "Использование:\n"
              << "  ai-girl [ПАРАМЕТРЫ]\n\n"
              << "Управление запущенным компаньоном:\n"
              << "  --status                 Показать текущую среду, привязку, модель, лимиты и ресурсы\n"
              << "  --bind <ЦЕЛЬ>            Привязать среду: auto, antigravity-app, antigravity-cli, codex-app, codex-cli, claude-cli\n"
              << "  --bind-window <КЛАСС>    Привязать к окну/IDE (class, address или часть заголовка окна)\n"
              << "    --env <СРЕДА>          Явно указать ИИ-бэкенд для окна (antigravity-app, codex-app, ...)\n"
              << "    --workspace <ПУТЬ>     Опционально закрепить папку проекта\n"
              << "  --unbind                 Сбросить привязку в авто-режим\n"
              << "  --diagnostics            Показать безопасный снимок мониторинга в JSON\n"
              << "  --session <ID|auto>      Выбрать сессию Codex вручную или автоматически\n"
              << "  --windows                Показать список открытых окон для привязки\n"
              << "  --switch <ИМЯ|auto>      Сменить персонажа (имя папки sprites/ или auto)\n"
              << "  --state <СОСТОЯНИЕ>      Установить активность (thinking, reading, working, notify, petted, auto)\n"
              << "  --demo                   Запустить интерактивную демонстрацию\n"
              << "  --welcome                Открыть панель управления\n"
              << "  --toggle-panel           Открыть или закрыть панель управления\n"
              << "  --quit                   Завершить процесс AIGirl\n\n"
              << "Параметры запуска маскота:\n"
              << "  --scale <ФАКТОР>         Масштаб маскота (по умолчанию: 1.0)\n"
              << "  --bottom                 Отображать под окнами (на рабочем столе)\n"
              << "  --no-welcome             Не показывать приветственное окно при запуске\n"
              << "  --watch                  Автоматически закрываться при выходе из привязанной/активной среды\n"
              << "  -v, --verbose, --debug   Всегда выводить подробный мониторинг состояния в терминал\n"
              << "  -q, --quiet              Отключить автовывод мониторинга при запуске из терминала\n"
              << "  -V, --version            Показать версию AIGirl\n"
              << "  -h, --help               Показать эту справку\n";
}

int AIGirlApp::run_client() {
    nlohmann::json cmd;
    cmd["command"] = opts_.client_cmd;
    if (opts_.client_cmd == "session") {
        cmd["id"] = opts_.cmd_arg;
    } else if (opts_.client_cmd == "say") {
        cmd["text"] = opts_.cmd_arg;
    } else if (opts_.client_cmd == "switch") {
        cmd["character"] = opts_.cmd_arg;
    } else if (opts_.client_cmd == "state") {
        cmd["state"] = opts_.cmd_arg;
    } else if (opts_.client_cmd == "bind") {
        cmd["target"] = opts_.cmd_arg;
        cmd["window"] = opts_.bind_window;
        cmd["env"] = opts_.bind_env;
        cmd["workspace"] = opts_.bind_workspace;
    }

    nlohmann::json resp = send_ipc_command(cmd);

    if (resp.value("status", "") == "error") {
        if (opts_.client_cmd == "windows") {
            HyprlandIPC hypr;
            auto wins = hypr.list_windows();
            if (wins.empty()) {
                std::cout << "Открытые окна не найдены (среда: " << hypr.compositor_name() << ").\n";
                return 1;
            }
            for (const auto& w : wins) {
                std::cout << "  " << w.address << " | " << w.wm_class << " | " << w.title << "\n";
            }
            return 0;
        }
        std::cerr << "❌ " << resp.value("message", "Неизвестная ошибка") << std::endl;
        return 1;
    }

    if (opts_.client_cmd == "diagnostics") {
        std::cout << resp.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
    } else if (opts_.client_cmd == "status") {
        std::cout << "✨ AIGirl Статус (C++20 Unified Edition):\n"
                  << "  Среда:       " << resp.value("active_env_label", "") << " [" << resp.value("active_env", "") << "]\n";
        if (const auto mode = resp.value("session_mode", ""); mode == "chat" || mode == "work" || mode == "code") {
            const char* mode_label = mode == "chat" ? "Chat" : (mode == "work" ? "GPT Work" : "Code");
            std::cout << "  Режим:       " << mode_label << "\n";
        }
        std::cout << "  Персонаж:    " << resp.value("display_name", "") << " [" << resp.value("character", "") << "]\n"
                  << "  Модель AI:   " << resp.value("raw_model", "") << "\n"
                  << "  Сессия:      " << resp.value("session_file", "") << "\n"
                  << "  Состояние:   " << resp.value("state", "") << "\n"
                  << "  Активность:  " << resp.value("activity", "") << "\n";

        if (resp.contains("binding") && resp["binding"].is_object()) {
            const auto& b = resp["binding"];
            std::cout << "  Привязка:    " << b.value("target", "auto");
            if (b.contains("window") && b["window"].is_object()) {
                const auto& w = b["window"];
                std::string wcls = w.value("wm_class", "");
                std::string ws = w.value("workspace_path", "");
                if (!wcls.empty()) std::cout << " (окно: " << wcls << ")";
                if (!ws.empty()) std::cout << " (проект: " << ws << ")";
            }
            std::cout << "\n";
        }
        if (resp.contains("rate_limits") && resp["rate_limits"].is_object()) {
            const auto& rl = resp["rate_limits"];
            auto fmt_pct = [](const nlohmann::json& w) -> std::string {
                if (!w.is_object() || !w.contains("remaining_percent") || !w["remaining_percent"].is_number()) return "—";
                return std::to_string(static_cast<int>(std::lround(w["remaining_percent"].get<double>()))) + "%";
            };
            if (rl.contains("primary") || rl.contains("secondary")) {
                std::cout << "  Лимиты:      5ч " << fmt_pct(rl.value("primary", nlohmann::json::object()))
                          << "  |  Неделя " << fmt_pct(rl.value("secondary", nlohmann::json::object())) << "\n";
            } else if (rl.contains("usage_status") && rl["usage_status"].is_string()) {
                const auto st = rl["usage_status"].get<std::string>();
                if (st == "cli_missing") std::cout << "  Лимиты:      не установлен Antigravity CLI (agy)\n";
                else if (st == "region_unavailable") std::cout << "  Лимиты:      недоступны в текущем регионе (Antigravity CLI)\n";
                else if (st == "account_ineligible") std::cout << "  Лимиты:      аккаунт не поддерживает квоты Antigravity CLI\n";
                else if (st == "sign_in_required") std::cout << "  Лимиты:      требуется вход в Antigravity CLI\n";
                else if (st == "no_account_quota") std::cout << "  Лимиты:      квоты аккаунта не предоставлены\n";
                else if (st == "unavailable") std::cout << "  Лимиты:      не удалось получить через Antigravity CLI\n";
            }
        }
        if (resp.contains("secondary") && resp["secondary"].is_object() && resp["secondary"].value("visible", false)) {
            const auto& sec = resp["secondary"];
            std::cout << "  Второй агент: " << sec.value("display_name", "") << " [" << sec.value("character", "")
                      << "] · " << sec.value("env_label", "") << " · " << sec.value("state", "") << "\n";
        }
        if (resp.contains("resources")) {
            auto res = resp["resources"];
            std::cout << "  ОЗУ (RSS):   " << res.value("rss_mb", 0.0) << " MB\n";
        }
    } else if (opts_.client_cmd == "windows") {
        auto wins = resp.value("windows", nlohmann::json::array());
        if (wins.empty()) {
            std::cout << "Открытых окон не найдено.\n";
        } else {
            const std::string comp = resp.value("compositor", std::string{});
            std::cout << "Открытые окна" << (comp.empty() ? "" : (" (" + comp + ")")) << ":\n";
            for (const auto& w : wins) {
                std::cout << "  " << w.value("address", "") << " | " << w.value("wm_class", "")
                          << " | " << w.value("title", "") << "\n";
            }
        }
    } else {
        std::cout << "✅ " << resp.value("message", "Успешно") << std::endl;
    }

    return 0;
}

#ifndef _WIN32
namespace {

int g_signal_pipe[2] = {-1, -1};

void handle_unix_signal(int) {
    if (g_signal_pipe[1] >= 0) {
        char byte = 1;
        [[maybe_unused]] const ssize_t written = write(g_signal_pipe[1], &byte, 1);
    }
}

} // namespace
#endif

int AIGirlApp::run_daemon() {
    configure_terminal_log(opts_.log_mode > 0 ? TerminalLogMode::ON
                                              : (opts_.log_mode < 0 ? TerminalLogMode::OFF : TerminalLogMode::AUTO));
#ifdef _WIN32
    if (const auto exe = current_executable_path(); !exe.empty()) {
        SetCurrentDirectoryW(exe.parent_path().c_str());
    }
#elif defined(__APPLE__)
    macos_enrich_gui_path();
#else
    // On Wayland compositors without wlr-layer-shell (e.g. GNOME / Mutter), xdg_toplevel
    // windows cannot self-position or stay above other windows. If XWayland is available and
    // the user did not force QT_QPA_PLATFORM, use xcb so the mascot overlay positions smoothly.
    const char* qpa_env = std::getenv("QT_QPA_PLATFORM");
    const char* wayland_env = std::getenv("WAYLAND_DISPLAY");
    const char* display_env = std::getenv("DISPLAY");
    if ((!qpa_env || !*qpa_env) && wayland_env && *wayland_env &&
        display_env && *display_env && !overlay_wayland_has_layer_shell()) {
        setenv("QT_QPA_PLATFORM", "xcb", 0);
        terminal_log("INFO", "QPA", "wlr-layer-shell unavailable; switching QT_QPA_PLATFORM=xcb for XWayland overlay");
    }
#endif
    int argc = 1;
    char arg0[] = "ai-girl";
    char* argv[] = {arg0, nullptr};
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("AIGirl"));
    QGuiApplication::setDesktopFileName(QStringLiteral("aigirl"));
    app.setQuitOnLastWindowClosed(false);
#ifdef __APPLE__
    macos_set_activation_policy(false);
#endif
    if (const auto icon_path = resolve_app_icon_path(); !icon_path.empty()) {
        app.setWindowIcon(QIcon(QString::fromStdString(path_utf8(icon_path))));
    } else {
        app.setWindowIcon(QIcon::fromTheme(QStringLiteral("aigirl")));
    }

    const char* no_cfg_env = std::getenv("AIGIRL_NO_CONFIG");
    const bool no_cfg = (no_cfg_env && std::string_view(no_cfg_env) == "1");
    std::error_code cfg_ec;
    const bool config_existed = !no_cfg && std::filesystem::is_regular_file(get_config_path(), cfg_ec);

    AppConfig cfg = load_config();
    if (opts_.has_layer_flag) cfg.layer_overlay = opts_.layer_overlay;

#ifndef AIGIRL_VERSION
#define AIGIRL_VERSION "v0.1.0-OB"
#endif
    const std::string previous_version = cfg.last_seen_version;
    const bool version_upgraded = config_existed && previous_version != AIGIRL_VERSION;
    const std::string whats_new_from = previous_version;
    if (!no_cfg && cfg.last_seen_version != AIGIRL_VERSION) {
        cfg.last_seen_version = AIGIRL_VERSION;
        save_config(cfg);
    }

    if (terminal_log_enabled()) {
        const std::string qpa = QGuiApplication::platformName().toStdString();
        const char* desktop = std::getenv("XDG_CURRENT_DESKTOP");
        const char* wayland_disp = std::getenv("WAYLAND_DISPLAY");
        const char* x11_disp = std::getenv("DISPLAY");
#ifdef _WIN32
        const char* overlay_mode = "win32";
#elif defined(__APPLE__)
        const char* overlay_mode = "macos-cocoa";
#else
        const char* overlay_mode = overlay_is_supported() ? "layer-shell" : (overlay_is_x11() ? "x11" : "toplevel");
#endif
        HyprlandIPC init_hypr;
        char init_buf[512];
        std::snprintf(init_buf, sizeof(init_buf),
                      "AIGirl %s | PID=%lld | Qt=%s | QPA=%s | desktop=%s | compositor=%s | overlay=%s | WAYLAND=%s | DISPLAY=%s | ipc=%s",
                      AIGIRL_VERSION,
                      static_cast<long long>(current_process_id()),
                      qVersion(),
                      qpa.c_str(),
                      (desktop && *desktop) ? desktop : "-",
                      init_hypr.compositor_name().c_str(),
                      overlay_mode,
                      (wayland_disp && *wayland_disp) ? wayland_disp : "-",
                      (x11_disp && *x11_disp) ? x11_disp : "-",
                      get_socket_path().c_str());
        terminal_log("INFO", "INIT", init_buf);
    }

    auto watcher = std::make_shared<ModelWatcher>(cfg, true);
    clear_monitor_dismissed();
    PetWindow pet(watcher, opts_.scale_override ? opts_.scale : static_cast<float>(cfg.appearance.mascot_scale),
                  cfg.layer_overlay, opts_.watch_env || cfg.watch_environment);
    pet.set_whats_new_previous_version(whats_new_from);

    IPCServer ipc(&pet);
    ipc.start();
    pet.init_panel_shortcut();
    pet.log_startup_snapshot();

#ifndef _WIN32
    std::unique_ptr<QSocketNotifier> signal_notifier;
    if (create_pipe_cloexec(g_signal_pipe, true)) {
        signal_notifier = std::make_unique<QSocketNotifier>(g_signal_pipe[0], QSocketNotifier::Read);
        QObject::connect(signal_notifier.get(), &QSocketNotifier::activated, [&pet] {
            char buf[32];
            while (read(g_signal_pipe[0], buf, sizeof(buf)) > 0) {}
            terminal_log("INFO", "SIGNAL", "SIGINT/SIGTERM received; initiating graceful shutdown");
            pet.quit(false);
        });
        std::signal(SIGINT, handle_unix_signal);
        std::signal(SIGTERM, handle_unix_signal);
    }
#endif

    const bool has_session_override =
        std::getenv("AIGIRL_NO_WELCOME") ||
        std::getenv("CODEXGIRL_SESSION_FILE") ||
        std::getenv("AIGIRL_CODEX_SESSION_FILE");
    const bool suppress_whats_new = (std::string_view(AIGIRL_VERSION) == "v0.1.0-OB");
    const bool show_whats_new_now =
        !suppress_whats_new && !no_cfg && !has_session_override && (opts_.just_updated || version_upgraded);
    const bool open_welcome_now =
        opts_.open_welcome || opts_.toggle_panel || show_whats_new_now ||
        (cfg.show_welcome_on_start && !opts_.watch_env && !opts_.no_welcome && !has_session_override);
    if (open_welcome_now) {
        pet.show_welcome();
    } else {
        pet.show();
    }
    if (show_whats_new_now) {
        QTimer::singleShot(450, &app, [&pet, whats_new_from] { pet.show_whats_new(whats_new_from); });
    }
    const int rc = app.exec();

    if (terminal_log_enabled()) {
        char bye_buf[192];
        std::snprintf(bye_buf, sizeof(bye_buf), "exiting rc=%d | uptime=%.1fs | final_rss=%.1fMB",
                      rc, terminal_uptime_sec(), Metrics::get_memory_rss_mb());
        terminal_log("INFO", "SHUTDOWN", bye_buf);
    }
    ipc.stop();
#ifndef _WIN32
    std::signal(SIGINT, SIG_DFL);
    std::signal(SIGTERM, SIG_DFL);
    signal_notifier.reset();
    if (g_signal_pipe[0] >= 0) {
        close(g_signal_pipe[0]);
        g_signal_pipe[0] = -1;
    }
    if (g_signal_pipe[1] >= 0) {
        close(g_signal_pipe[1]);
        g_signal_pipe[1] = -1;
    }
#endif
    return rc;
}

int AIGirlApp::run() {
#ifdef _WIN32
    if ((opts_.is_client_cmd || show_help_ || show_version_ || parse_error_) && AttachConsole(ATTACH_PARENT_PROCESS)) {
        SetConsoleOutputCP(CP_UTF8);
        std::freopen("CONOUT$", "w", stdout);
        std::freopen("CONOUT$", "w", stderr);
    }
#else
    std::signal(SIGPIPE, SIG_IGN);
#endif
    if (parse_error_) {
        return 1;
    }
    if (show_help_) {
        print_help();
        return 0;
    }
    if (show_version_) {
#ifndef AIGIRL_VERSION
#define AIGIRL_VERSION "v0.1.0-OB"
#endif
        std::cout << "AIGirl " << AIGIRL_VERSION << '\n';
        return 0;
    }

    if (opts_.is_client_cmd) {
        return run_client();
    }

    auto forward_to_existing = [&]() -> int {
        if (opts_.toggle_panel) {
            return send_ipc_command({{"command", "panel"}, {"action", "toggle"}}).value("status", "") == "ok" ? 0 : 1;
        }
        if (opts_.open_welcome || opts_.just_updated) {
            nlohmann::json cmd = {{"command", "welcome"}};
            if (opts_.just_updated) cmd["whats_new"] = true;
            nlohmann::json wresp = send_ipc_command(cmd);
            if (wresp.value("status", "") == "ok") {
                std::cout << "✅ " << wresp.value("message", "Окно приветствия открыто") << std::endl;
                return 0;
            }
            return 1;
        }
        if (opts_.watch_env) {
            return send_ipc_command({{"command", "watch"}}).value("status", "") == "ok" ? 0 : 1;
        }
        send_ipc_command({{"command", "state"}, {"state", "petted"}});
        std::cout << "✨ AIGirl уже запущена. Используется существующий компаньон.\n";
        return 0;
    };

    SingleInstanceLock instance_lock;
    if (!instance_lock.acquire_app_lock()) {
        // Another ai-girl instance is already running or initializing its IPC pipe/socket.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
        nlohmann::json ping;
        while (std::chrono::steady_clock::now() < deadline) {
            ping = send_ipc_command({{"command", "status"}});
            if (ping.value("status", "") == "ok") {
                return forward_to_existing();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        std::cout << "✨ AIGirl уже запускается. Используется существующий компаньон.\n";
        return 0;
    }

    // Fallback check in case an older instance without a lock is already serving IPC.
    nlohmann::json ping = send_ipc_command({{"command", "status"}});
    if (ping.value("status", "") == "ok") {
        instance_lock.release();
        return forward_to_existing();
    }

    return run_daemon();
}

} // namespace aigirl
