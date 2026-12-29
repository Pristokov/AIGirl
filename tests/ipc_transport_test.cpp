#include "ipc_transport.hpp"
#include <csignal>
#include <future>
#include <iostream>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>

using namespace aigirl;
using nlohmann::json;
using namespace std::chrono_literals;

static void expect(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct Pair {
    int fd[2];
    Pair() {
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, fd)) throw std::runtime_error("socketpair");
        for (int socket : fd) set_ipc_timeout(socket);
    }
    ~Pair() { for (int socket : fd) if (socket >= 0) close(socket); }
};

int main() {
    std::signal(SIGPIPE, SIG_DFL);
    try {
        {
            Pair p;
            close(p.fd[1]); p.fd[1] = -1;
            expect(!write_ipc_json(p.fd[0], {{"status", "ok"}}), "closed peer was accepted");
        }
        {
            Pair p;
            auto reader = std::async(std::launch::async, [&] { return receive_ipc_json(p.fd[0]); });
            std::string first = "{\"command\":";
            write(p.fd[1], first.data(), first.size());
            expect(reader.wait_for(40ms) == std::future_status::timeout, "partial JSON consumed");
            std::string last = "\"status\"}";
            write(p.fd[1], last.data(), last.size());
            expect(reader.get() == json{{"command", "status"}}, "fragmented request lost");
        }
        {
            Pair p;
            int small = 1024;
            setsockopt(p.fd[1], SOL_SOCKET, SO_SNDBUF, &small, sizeof(small));
            json large = {{"status", "ok"}, {"session_file", std::string(200000, 'x')}};
            auto writer = std::async(std::launch::async, [&] { return write_ipc_json(p.fd[1], large); });
            expect(receive_ipc_json(p.fd[0]) == large, "large response truncated");
            expect(writer.get(), "large send failed");
        }
        for (auto input : {std::string("{broken}\n"), std::string("{\"status\":")}) {
            Pair p;
            write(p.fd[1], input.data(), input.size());
            close(p.fd[1]); p.fd[1] = -1;
            bool rejected = false;
            try { receive_ipc_json(p.fd[0]); } catch (const std::exception&) { rejected = true; }
            expect(rejected, "invalid response treated as success");
        }
        {
            Pair p;
            write(p.fd[1], "{", 1);
            bool rejected = false;
            try { receive_ipc_json(p.fd[0]); } catch (const std::exception&) { rejected = true; }
            expect(rejected, "silent client must time out");
        }
        std::cout << "IPC transport checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
