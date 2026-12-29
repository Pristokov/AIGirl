// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "ipc.hpp"
#include "audio.hpp"
#include "binding.hpp"
#include "desktop_overlay.hpp"
#include "ipc_transport.hpp"
#include "metrics.hpp"
#include "platform.hpp"
#include "terminal_log.hpp"
#include "window.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <future>
#ifdef _WIN32
#include <sddl.h>
#else
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif
#include <QCoreApplication>
#include <QMetaObject>
#include <QTimer>

namespace aigirl {

#ifdef _WIN32
namespace {

nlohmann::json read_pipe_json(HANDLE pipe) {
    std::string input;
    char buf[4096];
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    for (;;) {
        if (std::chrono::steady_clock::now() >= deadline) {
            throw std::runtime_error("IPC receive timeout");
        }
        DWORD avail = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr)) {
            const DWORD err = GetLastError();
            if (err == ERROR_BROKEN_PIPE && !input.empty()) break;
            throw std::runtime_error("IPC pipe closed");
        }
        if (avail == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        DWORD read_now = 0;
        const DWORD to_read = std::min<DWORD>(avail, sizeof(buf));
        if (!ReadFile(pipe, buf, to_read, &read_now, nullptr) || read_now == 0) {
            throw std::runtime_error("IPC read failed");
        }
        input.append(buf, read_now);
        if (input.size() > 1024 * 1024) throw std::runtime_error("IPC message exceeds 1 MiB");
        auto parsed = nlohmann::json::parse(input, nullptr, false);
        if (!parsed.is_discarded()) {
            if (!parsed.is_object()) throw std::runtime_error("IPC message must be an object");
            return parsed;
        }
        if (input.find('\n') != std::string::npos) throw std::runtime_error("Invalid IPC JSON");
    }
    auto parsed = nlohmann::json::parse(input, nullptr, false);
    if (!parsed.is_object()) throw std::runtime_error("Invalid IPC JSON");
    return parsed;
}

bool write_pipe_json(HANDLE pipe, const nlohmann::json& value) {
    const auto output = value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + '\n';
    size_t offset = 0;
    while (offset < output.size()) {
        DWORD written = 0;
        if (!WriteFile(pipe, output.data() + offset, static_cast<DWORD>(output.size() - offset), &written, nullptr) ||
            written == 0) {
            return false;
        }
        offset += written;
    }
    FlushFileBuffers(pipe);
    return true;
}

} // namespace

std::string get_socket_path() {
    if (const char* override_sock = std::getenv("AIGIRL_SOCKET_PATH"); override_sock && *override_sock) {
        return override_sock;
    }
    std::string user = "user";
    if (const char* u = std::getenv("USERNAME"); u && *u) {
        user.clear();
        for (const char* p = u; *p; ++p) {
            const unsigned char c = static_cast<unsigned char>(*p);
            user.push_back(std::isalnum(c) ? static_cast<char>(c) : '_');
        }
        if (user.empty()) user = "user";
    }
    return "\\\\.\\pipe\\AIGirl_" + user;
}

IPCServer::IPCServer(PetWindow* pet) : pet_(pet) {
    socket_path_ = get_socket_path();
}

IPCServer::~IPCServer() {
    stop();
}

void IPCServer::start() {
    alive_->store(true);
    running_ = true;
    server_thread_ = std::thread(&IPCServer::server_loop, this);
}

void IPCServer::stop() {
    alive_->store(false);
    if (!running_) return;
    running_ = false;
    // Wake ConnectNamedPipe by briefly connecting a dummy client.
    const auto wide_name = utf8_to_wide(socket_path_);
    HANDLE wake = CreateFileW(wide_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (wake != INVALID_HANDLE_VALUE) CloseHandle(wake);
    if (server_thread_.joinable()) server_thread_.join();
}

void IPCServer::server_loop() {
    set_thread_name("ai-girl-ipc");
    const auto wide_name = utf8_to_wide(socket_path_);
    while (running_) {
        HANDLE pipe = CreateNamedPipeW(
            wide_name.c_str(),
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            PIPE_UNLIMITED_INSTANCES,
            65536, 65536, 2000, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }
        const BOOL connected = ConnectNamedPipe(pipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (!running_) {
            CloseHandle(pipe);
            break;
        }
        if (connected) {
            try {
                auto req = read_pipe_json(pipe);
                auto promise = std::make_shared<std::promise<nlohmann::json>>();
                auto result = promise->get_future();
                auto alive = alive_;
                if (QCoreApplication* app = QCoreApplication::instance()) {
                    QMetaObject::invokeMethod(app, [this, alive, req = std::move(req), promise]() {
                        if (!alive->load()) return;
                        promise->set_value(execute_command(req));
                    }, Qt::QueuedConnection);
                } else {
                    promise->set_value({{"status", "error"}, {"message", "Application loop not running"}});
                }
                bool aborted = false;
                while (result.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready) {
                    if (!running_) {
                        aborted = true;
                        break;
                    }
                }
                if (!aborted) {
                    write_pipe_json(pipe, result.get());
                }
            } catch (const std::exception& e) {
                write_pipe_json(pipe, {{"status", "error"}, {"message", e.what()}});
            }
            DisconnectNamedPipe(pipe);
        }
        CloseHandle(pipe);
    }
}

void IPCServer::handle_client(int) {}

#else
std::string get_socket_path() {
    if (const char* override_sock = std::getenv("AIGIRL_SOCKET_PATH"); override_sock && *override_sock) {
        return override_sock;
    }
    if (const char* runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime) {
        return std::string(runtime) + "/ai_girl.sock";
    }
#ifdef __APPLE__
    if (const char* tmpdir = std::getenv("TMPDIR"); tmpdir && *tmpdir) {
        std::string cand(tmpdir);
        while (cand.size() > 1 && cand.back() == '/') cand.pop_back();
        cand += "/ai_girl.sock";
        if (cand.size() < 96) return cand;
    }
#endif
    return "/tmp/ai_girl_" + std::to_string(getuid()) + ".sock";
}

IPCServer::IPCServer(PetWindow* pet) : pet_(pet) {
    socket_path_ = get_socket_path();
}

IPCServer::~IPCServer() {
    stop();
}

void IPCServer::start() {
    struct sockaddr_un addr{};
    if (socket_path_.size() >= sizeof(addr.sun_path)) {
        terminal_log("ERROR", "IPC", "socket path exceeds sun_path limit: " + socket_path_);
        return;
    }

    std::error_code ec;
    std::filesystem::remove(socket_path_, ec);

    server_fd_ = create_unix_socket(false);
    if (server_fd_ < 0) {
        terminal_log("ERROR", "IPC", std::string("socket() failed: ") + std::strerror(errno));
        return;
    }

    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, socket_path_.c_str(), sizeof(addr.sun_path) - 1);

    if (bind(server_fd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        terminal_log("ERROR", "IPC", "bind(" + socket_path_ + ") failed: " + std::strerror(errno));
        close(server_fd_);
        server_fd_ = -1;
        return;
    }
    chmod(socket_path_.c_str(), 0600);

    if (listen(server_fd_, 16) < 0) {
        terminal_log("ERROR", "IPC", std::string("listen() failed: ") + std::strerror(errno));
        close(server_fd_);
        server_fd_ = -1;
        std::filesystem::remove(socket_path_, ec);
        return;
    }

    alive_->store(true);
    running_ = true;
    server_thread_ = std::thread(&IPCServer::server_loop, this);
    terminal_log("INFO", "IPC", "listening on " + socket_path_ + " (mode 0600)");
}

void IPCServer::stop() {
    alive_->store(false);
    if (!running_) return;
    running_ = false;
    if (server_fd_ >= 0) {
        shutdown(server_fd_, SHUT_RDWR);
    }
    if (server_thread_.joinable()) server_thread_.join();
    if (server_fd_ >= 0) {
        close(server_fd_);
        server_fd_ = -1;
    }
    std::error_code ec;
    std::filesystem::remove(socket_path_, ec);
}

void IPCServer::server_loop() {
    set_thread_name("ai-girl-ipc");
    while (running_) {
        int client_fd = accept_cloexec(server_fd_);
        if (!running_) {
            if (client_fd >= 0) close(client_fd);
            break;
        }
        if (client_fd >= 0) {
            handle_client(client_fd);
        } else {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK || errno == ECONNABORTED) {
                continue;
            }
            break;
        }
    }
}

void IPCServer::handle_client(int client_fd) {
    set_ipc_timeout(client_fd);
    try {
        auto req = receive_ipc_json(client_fd);
        auto promise = std::make_shared<std::promise<nlohmann::json>>();
        auto result = promise->get_future();
        auto alive = alive_;
        if (QCoreApplication* app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(app, [this, alive, req = std::move(req), promise]() {
                if (!alive->load()) return;
                promise->set_value(execute_command(req));
            }, Qt::QueuedConnection);
        } else {
            promise->set_value({{"status", "error"}, {"message", "Application loop not running"}});
        }
        while (result.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready) {
            if (!running_) {
                close(client_fd);
                return;
            }
        }
        write_ipc_json(client_fd, result.get());
    } catch (const std::exception& e) {
        write_ipc_json(client_fd, {{"status", "error"}, {"message", e.what()}});
    }
    close(client_fd);
}
#endif

nlohmann::json IPCServer::execute_command(const nlohmann::json& req) {
    const auto started = std::chrono::steady_clock::now();
    nlohmann::json resp;
    resp["status"] = "ok";
    std::string cmd;

    try {
        cmd = req.value("command", "");
        auto watcher = pet_->get_watcher();

        if (cmd == "status") {
            resp["speech_visible"] = pet_->is_speech_visible();
            resp["welcome_visible"] = pet_->is_welcome_visible();
            resp["mascot_visible"] = pet_->is_mascot_visible();
            resp["panel"] = pet_->panel_status();
            resp["limits_visible"] = pet_->are_limits_visible();
            resp["demo_running"] = pet_->is_demo_running();
            resp["character"] = pet_->get_current_char_key();
            resp["display_name"] = pet_->get_current_display_name();
            resp["state"] = state_to_string(pet_->get_state());
            resp["activity"] = state_to_string(watcher->get_current_activity());
            auto forced_act = watcher->get_forced_activity();
            resp["forced_activity"] = forced_act ? state_to_string(*forced_act) : "none";
            auto pos = pet_->get_position();
            resp["position"] = {{"x", pos.first}, {"y", pos.second}};
            resp["raw_model"] = watcher->get_current_raw_model();
            resp["session_mode"] = watcher->current_session().mode;
            resp["active_env"] = env_kind_to_string(watcher->get_active_env());
            resp["active_env_label"] = env_kind_label(watcher->get_active_env());
            resp["binding"] = config_to_json(watcher->get_config());
            resp["rate_limits"] = watcher->get_rate_limits();
            resp["session_file"] = watcher->get_session_path();
            resp["secondary"] = pet_->secondary_status();
            resp["companions"] = pet_->companions_status();
            resp["watch_env"] = pet_->is_watch_enabled();
            resp["autostart"] = pet_->is_autostart_enabled();
            auto forced_char = watcher->get_forced_character();
            resp["forced"] = forced_char ? *forced_char : "none";
            resp["compositor"] = pet_->get_hyprland().compositor_name();
#ifdef _WIN32
            resp["overlay_mode"] = "win32";
#else
            resp["overlay_mode"] = overlay_is_supported() ? "layer-shell" : (overlay_is_x11() ? "x11" : "toplevel");
#endif
            resp["resources"] = Metrics::get_dict();
        } else if (cmd == "diagnostics") {
            resp.update(watcher->diagnostics());
        } else if (cmd == "session") {
            const auto id = req.value("id", "");
            if (id.empty() || !pet_->select_codex_session(id)) {
                resp["status"] = "error";
                resp["message"] = "Сессия недоступна для выбранной привязки";
            } else {
                resp["message"] = id == "auto" ? "Включён автоматический выбор сессии" : "Сессия: " + id;
            }
        } else if (cmd == "windows") {
            nlohmann::json wins = nlohmann::json::array();
            for (const auto& w : pet_->get_hyprland().list_windows()) {
                wins.push_back({
                    {"address", w.address},
                    {"wm_class", w.wm_class},
                    {"initial_class", w.initial_class},
                    {"title", w.title},
                    {"pid", w.pid},
                    {"monitor_id", w.monitor_id}
                });
            }
            resp["compositor"] = pet_->get_hyprland().compositor_name();
            resp["windows"] = wins;
        } else if (cmd == "bind") {
            auto cfg = watcher->get_config();
            std::string target_str = req.value("target", "");
            std::string window_query = req.value("window", "");
            std::string env_override = req.value("env", "");
            std::string workspace = req.value("workspace", "");

            bool has_track_override = false;
            auto apply_bool_opt = [&](const char* key, bool& dst) {
                if (req.contains(key) && req[key].is_boolean()) {
                    dst = req[key].get<bool>();
                    has_track_override = true;
                }
            };
            apply_bool_opt("track_antigravity_app", cfg.track_antigravity_app);
            apply_bool_opt("track_antigravity_cli", cfg.track_antigravity_cli);
            apply_bool_opt("track_codex_app", cfg.track_codex_app);
            apply_bool_opt("track_codex_cli", cfg.track_codex_cli);
            apply_bool_opt("track_claude_cli", cfg.track_claude_cli);
            apply_bool_opt("track_deepseek_harness", cfg.track_deepseek_harness);
            apply_bool_opt("show_welcome_on_start", cfg.show_welcome_on_start);
            apply_bool_opt("multi_agent_mascots", cfg.multi_agent_mascots);

            if (!window_query.empty()) {
                cfg.target = BindingTarget::BOUND_WINDOW;
                cfg.window = WindowBinding{};
                bool found = false;
                for (const auto& w : pet_->get_hyprland().list_windows()) {
                    if (w.address == window_query || w.wm_class == window_query ||
                        w.initial_class == window_query || w.title.find(window_query) != std::string::npos) {
                        cfg.window.address = w.address;
                        cfg.window.wm_class = w.wm_class;
                        cfg.window.initial_class = w.initial_class;
                        cfg.window.title_hint = w.title;
                        if (auto cwd = get_process_cwd(w.pid)) {
                            cfg.window.workspace_path = *cwd;
                        }
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    cfg.window.wm_class = window_query;
                }
                if (!env_override.empty()) {
                    auto parsed_env = string_to_env_kind(env_override);
                    if (!parsed_env) {
                        resp["status"] = "error";
                        resp["message"] = "Неизвестная среда: " + env_override;
                        return resp;
                    }
                    cfg.window.target_env = parsed_env;
                }
                if (!workspace.empty()) {
                    cfg.window.workspace_path = workspace;
                }
                pet_->apply_binding(cfg, true);
                resp["message"] = "Привязано окно IDE: " +
                    (!cfg.window.title_hint.empty() ? cfg.window.title_hint : cfg.window.wm_class);
            } else if (!target_str.empty()) {
                if (auto t = string_to_binding_target(target_str)) {
                    cfg.target = *t;
                    if (*t != BindingTarget::BOUND_WINDOW) {
                        cfg.window = WindowBinding{};
                    }
                    if (!workspace.empty()) {
                        cfg.window.workspace_path = workspace;
                    }
                    pet_->apply_binding(cfg, true);
                    resp["message"] = "Среда привязана: " + binding_target_label(cfg.target);
                } else {
                    resp["status"] = "error";
                    resp["message"] = "Неизвестная цель привязки: " + target_str;
                }
            } else if (has_track_override) {
                pet_->apply_binding(cfg, true);
                resp["message"] = "Настройки отслеживания обновлены";
            } else {
                resp["status"] = "error";
                resp["message"] = "Неизвестная цель привязки: " + target_str;
            }
        } else if (cmd == "unbind") {
            auto cfg = watcher->get_config();
            cfg.target = BindingTarget::AUTO;
            cfg.window = WindowBinding{};
            cfg.track_antigravity_app = true;
            cfg.track_antigravity_cli = true;
            cfg.track_codex_app = true;
            cfg.track_codex_cli = true;
            cfg.track_claude_cli = true;
            cfg.track_deepseek_harness = true;
            pet_->apply_binding(cfg, true);
            resp["message"] = "Привязка сброшена в Авто";
        } else if (cmd == "panel") {
            const auto action=req.value("action","show");
            if (action=="toggle") pet_->toggle_welcome();
            else if (action=="hide") pet_->hide_welcome();
            else if (action=="show") pet_->show_welcome();
            else if (action=="section") {
                if (!pet_->select_panel_page(req.value("section",""))) {
                    resp["status"]="error";resp["message"]="Неизвестный раздел панели";
                }
            } else {
                resp["status"]="error";resp["message"]="Неизвестная команда панели";
            }
        } else if (cmd == "welcome") {
            pet_->show_welcome();
            if (req.value("whats_new", false)) {
                QTimer::singleShot(250, QCoreApplication::instance(), [pet = pet_] {
                    pet->show_whats_new();
                });
            }
            resp["message"] = "Окно приветствия открыто";
        } else if (cmd == "switch") {
            auto id = req.value("character", "auto");
            const auto target = id == "auto" ? std::nullopt : std::make_optional(id);
            const auto env_str = req.value("env", "");
            if (const auto sec = pet_->get_companion_env(); env_str == "secondary" && sec) {
                pet_->select_character_for(*sec, target);
            } else if (env_str == "antigravity") {
                pet_->select_character_for(EnvKind::ANTIGRAVITY_APP, target);
            } else if (env_str == "codex") {
                pet_->select_character_for(EnvKind::CODEX_APP, target);
            } else if (env_str == "claude") {
                pet_->select_character_for(EnvKind::CLAUDE_CLI, target);
            } else if (env_str == "deepseek") {
                pet_->select_character_for(EnvKind::DEEPSEEK_HARNESS, target);
            } else if (auto env = string_to_env_kind(env_str)) {
                pet_->select_character_for(*env, target);
            } else {
                pet_->select_character(target);
            }
            pet_->refresh_welcome();
            resp["message"] = "Switching to " + id;
        } else if (cmd == "state") {
            auto state = req.value("state", "auto");
            std::transform(state.begin(), state.end(), state.begin(), [](unsigned char c) { return std::tolower(c); });
            const auto pose = string_to_state(state);
            if (state == "petted") pet_->force_petted(false);
            else if (state == "auto") watcher->set_forced_activity(std::nullopt);
            else if (state_to_string(pose) == state) watcher->set_forced_activity(pose);
            else resp["status"] = "error";
            resp["message"] = (resp["status"] == "ok" ? "Активность: " : "Неизвестная активность: ") + state;
        } else if (cmd == "say") {
            resp["status"] = "error";
            resp["message"] = "Реплики отключены; облачко появляется только на благодарность в чате и в демо.";
        } else if (cmd == "toggle_wander") {
            pet_->toggle_wander();
            resp["message"] = "Toggled wander";
        } else if (cmd == "demo") {
            pet_->start_demo();
            resp["message"] = "Интерактивная демонстрация запущена";
        } else if (cmd == "watch" || cmd == "watch_codex" || cmd == "watch_agy") {
            pet_->enable_watch();
            resp["message"] = "Environment lifecycle tracking enabled";
        } else if (cmd == "quit") {
            if (QCoreApplication* app = QCoreApplication::instance()) {
                QMetaObject::invokeMethod(app, [p = pet_] { p->quit(); }, Qt::QueuedConnection);
            }
            resp["message"] = "Exiting AIGirl";
        } else {
            resp["status"] = "error";
            resp["message"] = "Unknown command: " + cmd;
        }
    } catch (const std::exception& e) {
        resp["status"] = "error";
        resp["message"] = e.what();
    }

    if (terminal_log_enabled()) {
        const double ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        char log_buf[256];
        const std::string status = resp.value("status", "?");
        if (status == "error") {
            std::snprintf(log_buf, sizeof(log_buf), "cmd=%s -> error (%.2fms): %s",
                          cmd.c_str(), ms, resp.value("message", "").c_str());
            terminal_log("WARN", "IPC", log_buf);
        } else {
            std::snprintf(log_buf, sizeof(log_buf), "cmd=%s -> %s (%.2fms)",
                          cmd.c_str(), status.c_str(), ms);
            terminal_log("DEBUG", "IPC", log_buf);
        }
    }

    return resp;
}

nlohmann::json send_ipc_command(const nlohmann::json& cmd_dict) {
#ifdef _WIN32
    const auto wide_name = utf8_to_wide(get_socket_path());
    HANDLE pipe = CreateFileW(wide_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeW(wide_name.c_str(), 1500)) {
            pipe = CreateFileW(wide_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        }
    }
    if (pipe == INVALID_HANDLE_VALUE) {
        return {
            {"status", "error"},
            {"message", "AIGirl не запущена. Запустите 'ai-girl.exe'!"}
        };
    }
    nlohmann::json response;
    try {
        if (!write_pipe_json(pipe, cmd_dict)) throw std::runtime_error("IPC write failed");
        response = read_pipe_json(pipe);
    } catch (const std::exception& e) {
        response = {{"status", "error"}, {"message", e.what()}};
    }
    CloseHandle(pipe);
    return response;
#else
    std::string path = get_socket_path();
    struct sockaddr_un addr{};
    if (path.size() >= sizeof(addr.sun_path)) {
        return {{"status", "error"}, {"message", "IPC socket path is too long"}};
    }
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return {
            {"status", "error"},
            {"message", "AIGirl не запущена (нет сокета). Запустите 'ai-girl'!"}
        };
    }

    int fd = create_unix_socket(false);
    if (fd < 0) {
        return {{"status", "error"}, {"message", "Cannot open unix socket"}};
    }

    set_ipc_timeout(fd);

    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

    if (connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        const int err = errno;
        close(fd);
        if (err == ECONNREFUSED) {
            std::filesystem::remove(path, ec);
            return {
                {"status", "error"},
                {"message", "AIGirl не запущена (старый сокет очищен). Запустите 'ai-girl'!"}
            };
        }
        return {
            {"status", "error"},
            {"message", "Не удалось подключиться к сокету AIGirl: " + std::string(std::strerror(err))}
        };
    }

    nlohmann::json response;
    try {
        if (!write_ipc_json(fd, cmd_dict)) throw std::runtime_error("IPC write failed");
        response = receive_ipc_json(fd);
    } catch (const std::exception& e) {
        response = {{"status", "error"}, {"message", e.what()}};
    }
    close(fd);
    return response;
#endif
}

} // namespace aigirl
