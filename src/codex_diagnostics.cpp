// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "characters/model_registry.hpp"
#include "session_manager.hpp"

#include <chrono>
#include <csignal>
#include <iostream>
#include <thread>

namespace {
volatile std::sig_atomic_t stopped = 0;
void stop(int) { stopped = 1; }
}

int main(int argc, char** argv) {
    using namespace aigirl;
    using namespace std::chrono_literals;
    bool watch = false;
    std::string session_id;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        if (argument == "--watch") watch = true;
        else if (argument == "--session" && i + 1 < argc) session_id = argv[++i];
        else if (argument == "--help") {
            std::cout << "aigirl-codex [--watch] [--session ID]\n";
            return 0;
        } else {
            std::cerr << "Usage: aigirl-codex [--watch] [--session ID]\n";
            return 2;
        }
    }

    std::signal(SIGINT, &stop);
    std::signal(SIGTERM, &stop);
    SessionManager monitor(watch);
    ModelRegistry models;
    nlohmann::json previous;
    std::shared_ptr<const SessionInventory> previous_inventory;
    do {
        const auto inventory = monitor.poll();
        if (inventory->ready && inventory != previous_inventory) {
            previous_inventory = inventory;
            const auto* active = select_codex_session(*inventory, CodexSessionFilter::ANY, {}, session_id);
            const auto describe = [&](const SessionInfo& session) {
                auto info = session_diagnostics(session);
                const auto env = session.source == SessionSource::CODEX_CLI ? EnvKind::CODEX_CLI : EnvKind::CODEX_APP;
                const auto model = models.resolve(session.model, env);
                info["display_name"] = model.display_name;
                info["character"] = model.character;
                return info;
            };
            auto sessions = nlohmann::json::array();
            for (const auto& session : inventory->sessions) sessions.push_back(describe(session));
            auto errors = inventory->errors;
            if (!models.error().empty()) errors.push_back(models.error());
            if (!session_id.empty() && (!active || active->id != session_id)) {
                active = nullptr;
                errors.push_back("requested_session_unavailable");
            }
            SessionInfo unavailable;
            unavailable.state = TaskState::OFFLINE;
            unavailable.reason = "no_eligible_session";
            nlohmann::json value = {{"active", describe(active ? *active : unavailable)}, {"sources", inventory->sources},
                                    {"errors", std::move(errors)}, {"sessions", std::move(sessions)}};
            if (value != previous) {
                previous = value;
                std::cout << value.dump(watch ? -1 : 2, ' ', false, nlohmann::json::error_handler_t::replace) << std::endl;
            }
        }
        if (watch && !stopped) std::this_thread::sleep_for(250ms);
    } while (watch && !stopped);
}
