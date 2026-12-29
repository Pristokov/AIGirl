// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "thread_status_client.hpp"
#include "codex_event.hpp"

#include <QCryptographicHash>
#include <QRandomGenerator>
#include <QtEndian>
#include <cstdint>
#include <filesystem>

namespace aigirl {
namespace {

constexpr const char* kWsGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
constexpr size_t kMaxPayloadBytes = 1024 * 1024;

QByteArray expected_accept_key(const QByteArray& client_key) {
    return QCryptographicHash::hash(client_key + kWsGuid, QCryptographicHash::Sha1).toBase64();
}

} // namespace

ThreadStatusClient::ThreadStatusClient(std::string socket_path)
    : socket_path_(std::move(socket_path)) {}

ThreadStatusClient::~ThreadStatusClient() { disconnect(); }

void ThreadStatusClient::connect() {
#ifdef _WIN32
    connection_status_ = "socket_unavailable";
    return;
#else
    disconnect();
    socket_ = std::make_unique<QLocalSocket>();
    connecting_ = true;
    handshake_done_ = false;
    rx_buffer_.clear();
    fragment_buffer_.clear();
    fragment_text_ = false;

    QByteArray nonce(16, Qt::Uninitialized);
    for (int i = 0; i < 16; ++i) nonce[i] = static_cast<char>(QRandomGenerator::global()->bounded(256));
    ws_key_ = nonce.toBase64();

    auto weak = weak_from_this();
    auto* raw_sock = socket_.get();

    QObject::connect(raw_sock, &QLocalSocket::connected, raw_sock, [weak, raw_sock]() {
        const auto self = weak.lock();
        if (!self || self->socket_.get() != raw_sock) return;
        const QByteArray req =
            "GET / HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Key: " + self->ws_key_ + "\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n";
        raw_sock->write(req);
        raw_sock->flush();
    });

    QObject::connect(raw_sock, &QLocalSocket::readyRead, raw_sock, [weak, raw_sock]() {
        const auto self = weak.lock();
        if (!self || self->socket_.get() != raw_sock) return;
        self->on_ready_read();
    });

    QObject::connect(raw_sock, &QLocalSocket::errorOccurred, raw_sock, [weak, raw_sock](QLocalSocket::LocalSocketError) {
        const auto self = weak.lock();
        if (!self || self->socket_.get() != raw_sock) return;
        const bool was_connecting = self->connecting_;
        self->connecting_ = false;
        self->handshake_done_ = false;
        if (was_connecting) self->connection_status_ = "connection_failed";
    });

    QObject::connect(raw_sock, &QLocalSocket::disconnected, raw_sock, [weak, raw_sock]() {
        const auto self = weak.lock();
        if (!self || self->socket_.get() != raw_sock) return;
        self->connecting_ = false;
        self->handshake_done_ = false;
    });

    raw_sock->connectToServer(QString::fromStdString(socket_path_));
#endif
}

void ThreadStatusClient::disconnect() {
    if (socket_) {
        if (handshake_done_ && socket_->state() == QLocalSocket::ConnectedState) {
            send_frame(0x8, {});
        }
        socket_->disconnect();
        socket_->abort();
        socket_.reset();
    }
    rx_buffer_.clear();
    fragment_buffer_.clear();
    fragment_text_ = false;
    connecting_ = handshake_done_ = initialized_ = false;
    status_.reset();
    pending_id_ = 0;
}

void ThreadStatusClient::send_frame(uint8_t opcode, const QByteArray& payload) {
    if (!socket_ || socket_->state() != QLocalSocket::ConnectedState) return;
    QByteArray frame;
    const size_t len = static_cast<size_t>(payload.size());
    frame.reserve(static_cast<int>(len + 14));
    frame.append(static_cast<char>(0x80 | (opcode & 0x0f)));
    if (len < 126) {
        frame.append(static_cast<char>(0x80 | len));
    } else if (len <= 0xffff) {
        frame.append(static_cast<char>(0x80 | 126));
        const uint16_t n = qToBigEndian(static_cast<uint16_t>(len));
        frame.append(reinterpret_cast<const char*>(&n), 2);
    } else {
        frame.append(static_cast<char>(0x80 | 127));
        const uint64_t n = qToBigEndian(static_cast<uint64_t>(len));
        frame.append(reinterpret_cast<const char*>(&n), 8);
    }
    uint8_t mask[4];
    for (int i = 0; i < 4; ++i) {
        mask[i] = static_cast<uint8_t>(QRandomGenerator::global()->bounded(256));
        frame.append(static_cast<char>(mask[i]));
    }
    for (size_t i = 0; i < len; ++i) {
        frame.append(static_cast<char>(static_cast<uint8_t>(payload[static_cast<int>(i)]) ^ mask[i & 3]));
    }
    socket_->write(frame);
    socket_->flush();
}

void ThreadStatusClient::send(const nlohmann::json& message) {
    if (!socket_ || !handshake_done_ || socket_->state() != QLocalSocket::ConnectedState) return;
    const auto text = message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    send_frame(0x1, QByteArray(text.data(), static_cast<int>(text.size())));
}

void ThreadStatusClient::on_ready_read() {
    if (!socket_) return;
    rx_buffer_.append(socket_->readAll());
    if (rx_buffer_.size() > static_cast<int>(kMaxPayloadBytes * 2)) {
        disconnect();
        connection_status_ = "connection_lost_or_timed_out";
        return;
    }
    if (!handshake_done_) {
        const int end = rx_buffer_.indexOf("\r\n\r\n");
        if (end < 0) return;
        const QByteArray header = rx_buffer_.left(end);
        rx_buffer_.remove(0, end + 4);
        const QByteArray lower = header.toLower();
        const QByteArray expect = expected_accept_key(ws_key_);
        if (!lower.startsWith("http/1.1 101") || !header.contains(expect)) {
            disconnect();
            connection_status_ = "connection_failed";
            return;
        }
        handshake_done_ = true;
        connecting_ = false;
        send({{"id", 0}, {"method", "initialize"}, {"params", {
            {"clientInfo", {{"name", "aigirl"}, {"version", "0.1.0-OB"}}}
        }}});
    }
    process_frames();
}

void ThreadStatusClient::process_frames() {
    while (rx_buffer_.size() >= 2) {
        const auto b0 = static_cast<uint8_t>(rx_buffer_[0]);
        const auto b1 = static_cast<uint8_t>(rx_buffer_[1]);
        const bool fin = (b0 & 0x80) != 0;
        const uint8_t opcode = b0 & 0x0f;
        const bool masked = (b1 & 0x80) != 0;
        uint64_t len = b1 & 0x7f;
        size_t pos = 2;
        if (len == 126) {
            if (static_cast<size_t>(rx_buffer_.size()) < pos + 2) return;
            uint16_t raw = 0;
            std::memcpy(&raw, rx_buffer_.constData() + pos, 2);
            len = qFromBigEndian(raw);
            pos += 2;
        } else if (len == 127) {
            if (static_cast<size_t>(rx_buffer_.size()) < pos + 8) return;
            uint64_t raw = 0;
            std::memcpy(&raw, rx_buffer_.constData() + pos, 8);
            len = qFromBigEndian(raw);
            pos += 8;
        }
        if (len > kMaxPayloadBytes) {
            disconnect();
            connection_status_ = "connection_lost_or_timed_out";
            return;
        }
        const size_t mask_len = masked ? 4 : 0;
        if (static_cast<size_t>(rx_buffer_.size()) < pos + mask_len + len) return;
        QByteArray payload = rx_buffer_.mid(static_cast<int>(pos + mask_len), static_cast<int>(len));
        if (masked) {
            const auto* mask = reinterpret_cast<const uint8_t*>(rx_buffer_.constData() + pos);
            for (size_t i = 0; i < len; ++i) {
                payload[static_cast<int>(i)] = static_cast<char>(static_cast<uint8_t>(payload[static_cast<int>(i)]) ^ mask[i & 3]);
            }
        }
        rx_buffer_.remove(0, static_cast<int>(pos + mask_len + len));

        if (opcode == 0x8) {
            disconnect();
            return;
        }
        if (opcode == 0x9) {
            send_frame(0xA, payload);
            continue;
        }
        if (opcode == 0xA) continue;
        if (opcode == 0x1 || opcode == 0x0) {
            if (opcode == 0x1) {
                fragment_buffer_.clear();
                fragment_text_ = true;
            }
            if (!fragment_text_) continue;
            if (static_cast<size_t>(fragment_buffer_.size() + payload.size()) > kMaxPayloadBytes) {
                fragment_buffer_.clear();
                fragment_text_ = false;
                continue;
            }
            fragment_buffer_.append(payload);
            if (fin) {
                auto value = nlohmann::json::parse(fragment_buffer_.constData(),
                                                   fragment_buffer_.constData() + fragment_buffer_.size(),
                                                   nullptr, false);
                fragment_buffer_.clear();
                fragment_text_ = false;
                if (value.is_object()) receive(value);
            }
        }
    }
}

void ThreadStatusClient::update_status(const nlohmann::json& thread) {
    const auto state = parse_app_server_status(thread.value("status", nlohmann::json()));
    if (state) status_ = RuntimeStatus{*state, epoch_now()};
    else status_.reset();
}

void ThreadStatusClient::receive(const nlohmann::json& message) {
    if (!thread_id_.empty() && events_.size() < 256) {
        const auto params = message.value("params", nlohmann::json());
        if (json_string(params, "threadId") == thread_id_) {
            if (auto event = parse_app_server_event(message)) events_.emplace_back(thread_id_, std::move(*event));
        }
    }
    const auto id = message.value("id", nlohmann::json());
    if (message.value("method", nlohmann::json()) == "thread/status/changed") {
        const auto params = message.value("params", nlohmann::json());
        if (params.is_object() && params.value("threadId", nlohmann::json()) == thread_id_) {
            update_status(params);
            pending_id_ = 0;
        }
    } else if (id == 0 && message.contains("result")) {
        send({{"method", "initialized"}});
        initialized_ = true;
        connection_status_ = "connected";
        read_at_ = 0;
        limits_at_ = last_poll_now_ + 20.0;
        send({{"id", -1}, {"method", "account/rateLimits/read"}});
    } else if (id == -1) {
        const auto result = message.value("result", nlohmann::json());
        if (!result.is_object()) return;
        const auto by_id = result.value("rateLimitsByLimitId", nlohmann::json());
        if (by_id.is_object() && by_id.contains("codex")) limits_ = by_id["codex"];
        else if (result.contains("rateLimits")) limits_ = result["rateLimits"];
    } else if (message.value("method", nlohmann::json()) == "account/rateLimits/updated") {
        const auto params = message.value("params", nlohmann::json());
        if (!params.is_object()) return;
        const auto by_id = params.value("rateLimitsByLimitId", nlohmann::json());
        if (by_id.is_object() && by_id.contains("codex")) limits_ = by_id["codex"];
        else if (params.contains("rateLimits")) limits_ = params["rateLimits"];
    } else if (pending_id_ && id == pending_id_) {
        pending_id_ = 0;
        const auto result = message.value("result", nlohmann::json());
        const auto thread = result.is_object() ? result.value("thread", nlohmann::json()) : nlohmann::json();
        if (thread.is_object() && thread.value("id", nlohmann::json()) == thread_id_)
            update_status(thread);
        else
            status_.reset();
    }
}

std::optional<RuntimeStatus> ThreadStatusClient::poll(const std::string& thread_id, double now, bool enabled) {
    last_poll_now_ = now;
    if (!enabled) {
        if (socket_) disconnect();
        connection_status_ = "inactive";
        return std::nullopt;
    }
    if (thread_id_ != thread_id) {
        thread_id_ = thread_id;
        status_.reset();
        pending_id_ = 0;
        read_at_ = 0;
    }
    if (socket_ && ((!connecting_ && (!handshake_done_ || socket_->state() != QLocalSocket::ConnectedState)) ||
                    ((!initialized_ || pending_id_) && now >= deadline_))) {
        disconnect();
        connection_status_ = "connection_lost_or_timed_out";
        retry_at_ = now + 5;
    }
    if (!socket_ && now >= retry_at_) {
        std::error_code ec;
        if (std::filesystem::is_socket(socket_path_, ec)) {
            retry_at_ = now + 5;
            deadline_ = now + 5;
            connection_status_ = "connecting";
            connect();
        } else {
            retry_at_ = now + 1;
            connection_status_ = "socket_unavailable";
        }
    }
    if (initialized_ && !thread_id_.empty() && !pending_id_ && now >= read_at_) {
        pending_id_ = next_id_++;
        read_at_ = now + 1;
        deadline_ = now + 3;
        send({{"id", pending_id_}, {"method", "thread/read"}, {"params", {
            {"threadId", thread_id_}, {"includeTurns", false}
        }}});
    }
    if (initialized_ && now >= limits_at_) {
        limits_at_ = now + 20;
        send({{"id", -1}, {"method", "account/rateLimits/read"}});
    }
    return status_;
}

} // namespace aigirl
