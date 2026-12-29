// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <nlohmann/json.hpp>

namespace aigirl {

class PetWindow;

class IPCServer {
public:
    explicit IPCServer(PetWindow* pet);
    ~IPCServer();

    void start();
    void stop();

private:
    PetWindow* pet_;
    std::atomic<bool> running_{false};
    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(false)};
    int server_fd_{-1};
    std::string socket_path_;
    std::thread server_thread_;

    void server_loop();
    void handle_client(int client_fd);
    nlohmann::json execute_command(const nlohmann::json& req);
};

nlohmann::json send_ipc_command(const nlohmann::json& cmd_dict);
std::string get_socket_path();

} // namespace aigirl
