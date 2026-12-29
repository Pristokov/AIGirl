// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <QByteArray>
#include <QLocalSocket>
#include <nlohmann/json.hpp>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "session_state.hpp"

namespace aigirl {

// Reads the status of the selected thread from the already running Codex App Server
// over a local Unix socket using RFC 6455 WebSocket framing on Qt6::Network.
class ThreadStatusClient : public std::enable_shared_from_this<ThreadStatusClient> {
public:
    explicit ThreadStatusClient(std::string socket_path);
    ~ThreadStatusClient();
    std::optional<RuntimeStatus> poll(const std::string& thread_id, double now, bool enabled);
    std::vector<std::pair<std::string, SessionEvent>> take_events() { return std::exchange(events_, {}); }
    std::optional<nlohmann::json> take_limits() { return std::exchange(limits_, std::nullopt); }
    void trigger_limits_refresh() { limits_at_ = 0.0; }
    bool is_connected() const { return initialized_ && socket_ && socket_->state() == QLocalSocket::ConnectedState; }
    const std::string& socket_path() const { return socket_path_; }
    const std::string& connection_status() const { return connection_status_; }

private:
    void connect();
    void disconnect();
    void send(const nlohmann::json& message);
    void send_frame(uint8_t opcode, const QByteArray& payload);
    void on_ready_read();
    void process_frames();
    void receive(const nlohmann::json& message);
    void update_status(const nlohmann::json& thread);

    std::string socket_path_, thread_id_;
    std::unique_ptr<QLocalSocket> socket_;
    QByteArray rx_buffer_;
    QByteArray ws_key_;
    QByteArray fragment_buffer_;
    bool fragment_text_{false};
    bool connecting_{false}, handshake_done_{false}, initialized_{false};
    std::optional<RuntimeStatus> status_;
    std::vector<std::pair<std::string, SessionEvent>> events_;
    std::optional<nlohmann::json> limits_;
    std::string connection_status_{"not_checked"};
    double retry_at_{0}, read_at_{0}, deadline_{0}, limits_at_{0}, last_poll_now_{0};
    int next_id_{1}, pending_id_{0};
};

} // namespace aigirl
