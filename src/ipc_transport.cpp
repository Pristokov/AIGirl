// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "ipc_transport.hpp"
#include "platform.hpp"
#ifndef _WIN32
#include <cerrno>
#include <chrono>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>

namespace aigirl {
namespace {
using Clock = std::chrono::steady_clock;
bool wait_socket(int fd, short events, Clock::time_point deadline) {
    for (;;) {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (remaining <= 0) return false;
        pollfd socket{fd, events, 0};
        const auto result = poll(&socket, 1, static_cast<int>(remaining));
        if (result < 0 && errno == EINTR) continue;
        return result > 0;
    }
}
} // namespace
void set_ipc_timeout(int fd) {
    timeval timeout{2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
}

nlohmann::json receive_ipc_json(int fd) {
    std::string input;
    char buffer[4096];
    const auto deadline = Clock::now() + std::chrono::seconds(2);
    for (;;) {
        if (!wait_socket(fd, POLLIN, deadline)) throw std::runtime_error("IPC receive timeout");
        auto n = recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT);
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (n <= 0) throw std::runtime_error("Incomplete IPC message or receive timeout");
        input.append(buffer, static_cast<size_t>(n));
        if (input.size() > 1024 * 1024) throw std::runtime_error("IPC message exceeds 1 MiB");
        auto value = nlohmann::json::parse(input, nullptr, false);
        if (!value.is_discarded()) {
            if (!value.is_object()) throw std::runtime_error("IPC message must be an object");
            return value;
        }
        if (input.find('\n') != std::string::npos)
            throw std::runtime_error("Invalid IPC JSON");
    }
}

bool write_ipc_json(int fd, const nlohmann::json& value) {
    const auto output = value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + '\n';
    size_t offset = 0;
    const auto deadline = Clock::now() + std::chrono::seconds(2);
    while (offset < output.size()) {
        if (!wait_socket(fd, POLLOUT, deadline)) return false;
        iovec chunk{const_cast<char*>(output.data() + offset), output.size() - offset};
        msghdr message{};
        message.msg_iov = &chunk;
        message.msg_iovlen = 1;
        auto n = sendmsg(fd, &message, kMsgNoSignal | MSG_DONTWAIT);
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (n <= 0) return false;
        offset += static_cast<size_t>(n);
    }
    return true;
}
} // namespace aigirl
#endif
