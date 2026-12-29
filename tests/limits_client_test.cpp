#include "limits_client.hpp"
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <unistd.h>
using nlohmann::json;

int main(int argc, char** argv) {
    const std::string_view first_arg = argc > 1 ? argv[1] : "";
    if (first_arg == "usage" || first_arg == "--log-file") {
        const auto* test_mode = std::getenv("AIGIRL_TEST_AGY_MODE");
        const std::string_view mode = test_mode ? test_mode : "";
        if (mode == "inverted_braces") {
            std::cout << "} malformed output {\n";
            return 1;
        }
        if (mode == "region") {
            std::cerr << "Error: Eligibility check failed: Your current account is not eligible for Antigravity, "
                         "because it is not currently available in your location.\n";
            return 1;
        }
        if (mode == "legacy" && first_arg == "usage") {
            std::cerr << "Error: unknown command \"usage\"\n";
            return 1;
        }
        if (mode == "legacy_help" && first_arg == "usage") {
            std::cerr << "Usage of agy:\n  -p  Run a single prompt non-interactively\n";
            return 2;
        }
        const auto* count_file = std::getenv("AIGIRL_TEST_COUNTER_FILE");
        int count = 1;
        if (count_file && *count_file) {
            {
                std::ifstream in(count_file);
                if (in >> count) ++count;
            }
            std::ofstream out(count_file, std::ios::trunc);
            out << count;
        }
        const double frac_5h = count == 1 ? 0.45 : 0.44;
        const auto payload = json({
            {"conversation_id", ""},
            {"status", "SUCCESS"},
            {"command", {{"name", "usage"}, {"data", {{"groups", {{
                {"name", "Gemini Models"},
                {"description", "Models within this group: Gemini 4 Hydrogen"},
                {"buckets", {
                    {{"id", "gemini-weekly"}, {"window", "weekly"}, {"remaining_fraction", 0.85}, {"reset_time", "2099-12-08T09:43:52Z"}},
                    {{"id", "gemini-5h"}, {"window", "5h"}, {"remaining_fraction", frac_5h}, {"reset_time", "2099-12-02T00:52:41Z"}}
                }}
            }}}}}}}
        });
        if (first_arg == "usage") {
            if (mode == "stderr_braces") std::cerr << "CLI notice {broken: json}\n";
            else std::cerr << "CLI startup notice\n";
            std::cout << payload.at("command").at("data").dump(2) << '\n';
        } else {
            std::cout << payload.dump() << '\n';
        }
        return 0;
    }
    if (argc > 1) {
        std::string line;
        int reads = 0;
        while (std::getline(std::cin, line)) {
            const auto request = json::parse(line);
            const auto method = request.value("method", "");
            if (method == "initialize") {
                std::cout << "{\"id\":1,\"result\":{}}\n" << std::flush;
            } else if (method == "account/rateLimits/read") {
                std::cout << "{\"method\":\"account/updated\",\"params\":{}}\n";
                const auto response = json({{"id", 2}, {"result", {{"rateLimits", {
                    {"limitId", "codex"}, {"primary", {{"usedPercent", ++reads == 1 ? 81 : 82}}}
                }}}}}).dump() + '\n';
                std::cout << response.substr(0, 20) << std::flush;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                std::cout << response.substr(20) << std::flush;
            } else if (method != "initialized") return 2;
        }
        return 0;
    }
    try {
        aigirl::LimitsClient client(argv[0], .1);
        int updates = 0;
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (std::chrono::steady_clock::now() < end && updates < 2) {
            const auto before = std::chrono::steady_clock::now();
            const auto result = client.poll();
            if (std::chrono::steady_clock::now() - before > std::chrono::milliseconds(100))
                throw std::runtime_error("Account polling blocked the UI");
            if (result) {
                const int expected = ++updates == 1 ? 81 : 82;
                if ((*result)["primary"]["usedPercent"] != expected)
                    throw std::runtime_error("Wrong or stale account limit");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        client.stop();
        if (updates != 2) throw std::runtime_error("Account limits were not refreshed");

        char pattern[] = "/tmp/aigirl-agy-lim-XXXXXX";
        int fd = mkstemp(pattern);
        if (fd < 0) throw std::runtime_error("mkstemp failed");
        close(fd);
        std::filesystem::remove(pattern);
        setenv("AIGIRL_TEST_COUNTER_FILE", pattern, 1);

        aigirl::AntigravityLimitsClient agy_client(argv[0], 0.15);
        int agy_updates = 0;
        const auto agy_end = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (std::chrono::steady_clock::now() < agy_end && agy_updates < 2) {
            const auto before = std::chrono::steady_clock::now();
            const auto result = agy_client.poll();
            if (std::chrono::steady_clock::now() - before > std::chrono::milliseconds(100))
                throw std::runtime_error("Antigravity polling blocked the UI");
            if (result) {
                ++agy_updates;
                const auto& groups = (*result).at("groups");
                const double f5 = groups.at(0).at("buckets").at(1).at("remaining_fraction").get<double>();
                const double expected = agy_updates == 1 ? 0.45 : 0.44;
                if (std::abs(f5 - expected) > 1e-6)
                    throw std::runtime_error("Wrong Antigravity usage fraction");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        agy_client.stop();
        std::filesystem::remove(pattern);
        if (agy_updates != 2) throw std::runtime_error("Antigravity limits were not refreshed");

        unsetenv("AIGIRL_TEST_COUNTER_FILE");
        const auto request_usage = [&](const char* mode) {
            setenv("AIGIRL_TEST_AGY_MODE", mode, 1);
            aigirl::AntigravityLimitsClient fixture(argv[0], 0.15);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (std::chrono::steady_clock::now() < deadline) {
                if (auto result = fixture.poll()) return *result;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            throw std::runtime_error("No Antigravity response");
        };
        const auto legacy = request_usage("legacy");
        if (legacy.value("usage_status", "") != "available" || !legacy.contains("groups"))
            throw std::runtime_error("Older Antigravity CLI fallback did not load limits");
        const auto legacy_help = request_usage("legacy_help");
        if (legacy_help.value("usage_status", "") != "available" || !legacy_help.contains("groups"))
            throw std::runtime_error("Antigravity CLI printing usage help must fall back to -p /usage");
        const auto noisy = request_usage("stderr_braces");
        if (noisy.value("usage_status", "") != "available" || !noisy.contains("groups"))
            throw std::runtime_error("Stderr braces must not corrupt Antigravity JSON parsing");
        const auto inverted = request_usage("inverted_braces");
        if (inverted.value("usage_status", "") != "unavailable")
            throw std::runtime_error("Inverted braces in CLI output must safely return unavailable");
        const auto denied = request_usage("region");
        if (denied != json{{"usage_status", "region_unavailable"}})
            throw std::runtime_error("A region denial must report a sanitized reason without limits");
        unsetenv("AIGIRL_TEST_AGY_MODE");
        {
            aigirl::AntigravityLimitsClient missing("/nonexistent/aigirl-missing-agy", 0.15);
            const auto missing_res = missing.poll();
            if (!missing_res || *missing_res != json{{"usage_status", "cli_missing"}})
                throw std::runtime_error("Missing Antigravity CLI must report cli_missing");
        }

        std::cout << "Account & Antigravity quota polling checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
