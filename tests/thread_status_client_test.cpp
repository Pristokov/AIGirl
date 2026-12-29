#include "thread_status_client.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QLocalServer>
#include <QLocalSocket>
#include <QtEndian>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <unistd.h>

using namespace aigirl;
using namespace std::chrono_literals;
using nlohmann::json;

namespace {

constexpr const char* kWsGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

struct Fixture {
    std::string path;
    bool valid{true}, read_seen{}, quota_seen{};
    QLocalServer server;
    QLocalSocket* peer{};
    QByteArray rx;
    bool upgraded{};

    Fixture() {
        char tmpl[] = "/tmp/aigirl-app-server-XXXXXX";
        char* temp = mkdtemp(tmpl);
        if (!temp) throw std::runtime_error("temp socket path");
        path = std::string(temp) + "/server.sock";
        if (!server.listen(QString::fromStdString(path))) throw std::runtime_error("listen failed");
        QObject::connect(&server, &QLocalServer::newConnection, &server, [this]() {
            peer = server.nextPendingConnection();
            rx.clear();
            upgraded = false;
            QObject::connect(peer, &QLocalSocket::readyRead, peer, [this]() { on_data(); });
        });
    }

    ~Fixture() {
        if (peer) peer->abort();
        server.close();
        std::error_code ec;
        std::filesystem::remove(path, ec);
        std::filesystem::remove(std::filesystem::path(path).parent_path(), ec);
    }

    void send(const json& data) {
        if (!peer) return;
        const auto text = data.dump();
        const size_t len = text.size();
        QByteArray frame;
        frame.append(static_cast<char>(0x81));
        if (len < 126) {
            frame.append(static_cast<char>(len));
        } else {
            frame.append(static_cast<char>(126));
            const uint16_t n = qToBigEndian(static_cast<uint16_t>(len));
            frame.append(reinterpret_cast<const char*>(&n), 2);
        }
        frame.append(text.data(), static_cast<int>(len));
        peer->write(frame);
        peer->flush();
    }

    void on_data() {
        rx.append(peer->readAll());
        if (!upgraded) {
            const int end = rx.indexOf("\r\n\r\n");
            if (end < 0) return;
            const QByteArray hdr = rx.left(end);
            rx.remove(0, end + 4);
            QByteArray key;
            for (const auto& line : hdr.split('\n')) {
                if (line.toLower().startsWith("sec-websocket-key:")) {
                    key = line.mid(18).trimmed();
                    break;
                }
            }
            const QByteArray accept = QCryptographicHash::hash(key + kWsGuid, QCryptographicHash::Sha1).toBase64();
            peer->write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n");
            peer->flush();
            upgraded = true;
        }
        while (rx.size() >= 2) {
            const auto b0 = static_cast<uint8_t>(rx[0]);
            const auto b1 = static_cast<uint8_t>(rx[1]);
            const uint8_t op = b0 & 0x0f;
            const bool masked = (b1 & 0x80) != 0;
            uint64_t len = b1 & 0x7f;
            size_t pos = 2;
            if (len == 126) {
                if (static_cast<size_t>(rx.size()) < pos + 2) return;
                uint16_t raw = 0;
                std::memcpy(&raw, rx.constData() + pos, 2);
                len = qFromBigEndian(raw);
                pos += 2;
            }
            const size_t mask_len = masked ? 4 : 0;
            if (static_cast<size_t>(rx.size()) < pos + mask_len + len) return;
            QByteArray payload = rx.mid(static_cast<int>(pos + mask_len), static_cast<int>(len));
            if (masked) {
                const auto* mask = reinterpret_cast<const uint8_t*>(rx.constData() + pos);
                for (size_t i = 0; i < len; ++i)
                    payload[static_cast<int>(i)] = static_cast<char>(static_cast<uint8_t>(payload[static_cast<int>(i)]) ^ mask[i & 3]);
            }
            rx.remove(0, static_cast<int>(pos + mask_len + len));
            if (op == 0x1) receive(payload);
        }
    }

    void receive(const QByteArray& bytes) {
        const auto request = json::parse(bytes.constData(), bytes.constData() + bytes.size(), nullptr, false);
        if (!request.is_object()) { valid = false; return; }
        const auto id = request.value("id", json());
        const auto method = request.value("method", "");
        if (method == "initialize") {
            send({{"id", id}, {"result", json::object()}});
        } else if (method == "thread/read") {
            const auto params = request.value("params", json());
            valid &= params == json{{"threadId", "a"}, {"includeTurns", false}} ||
                     params == json{{"threadId", "b"}, {"includeTurns", false}};
            read_seen = true;
            const auto thread = params.value("threadId", "");
            const auto flags = thread == "a" ? json::array({"waitingOnApproval"}) : json::array();
            send({{"id", id}, {"result", {{"thread",
                {{"id", thread}, {"status", {{"type", "active"}, {"activeFlags", flags}}}}}}}});
        } else if (method == "account/rateLimits/read") {
            quota_seen = true;
            send({{"id", id}, {"result", {{"rateLimits", {{"limitId", "codex"}}}}}});
        } else if (method != "initialized") {
            valid = false;
        }
    }
};

void await_state(ThreadStatusClient& client, const std::string& id, TaskState expected) {
    const auto start = std::chrono::steady_clock::now();
    for (;;) {
        QCoreApplication::processEvents();
        const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const auto status = client.poll(id, elapsed, true);
        if (status && status->state == expected) return;
        if (elapsed > 3) throw std::runtime_error("expected live status missing: " + client.connection_status());
        std::this_thread::sleep_for(10ms);
    }
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        Fixture server;
        const auto client = std::make_shared<ThreadStatusClient>(server.path);
        await_state(*client, "a", TaskState::WAITING_APPROVAL);
        await_state(*client, "b", TaskState::WORKING);
        if (!server.valid || !server.read_seen || !server.quota_seen || !client->take_limits())
            throw std::runtime_error("passive App Server request set or quota mismatch");

        // Verify live push notification account/rateLimits/updated arrives immediately
        server.send({{"method", "account/rateLimits/updated"},
                     {"params", {{"rateLimits", {{"limitId", "codex"}, {"primary", {{"usedPercent", 17}}}}}}}});
        std::optional<json> pushed;
        const auto push_start = std::chrono::steady_clock::now();
        while (!pushed && std::chrono::steady_clock::now() - push_start < 2s) {
            QCoreApplication::processEvents();
            pushed = client->take_limits();
            if (!pushed) std::this_thread::sleep_for(10ms);
        }
        if (!pushed || pushed->value("primary", json::object()).value("usedPercent", -1) != 17)
            throw std::runtime_error("account/rateLimits/updated push was not captured");

        if (client->poll("b", 1.0, false))
            throw std::runtime_error("disconnected client retained status");
        std::cout << "Local App Server transport and approval isolation checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
