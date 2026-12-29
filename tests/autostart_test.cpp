#include "autostart.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;

namespace {

void expect(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("autostart test failed: " + msg);
}

} // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "aigirl-autostart-test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);

    try {
#ifndef _WIN32
        const fs::path test_sock = root / "ai_girl_test.sock";
        setenv("AIGIRL_SOCKET_PATH", test_sock.c_str(), 1);
#ifdef __APPLE__
        const fs::path agents_dir = root / "LaunchAgents";
        setenv("AIGIRL_LAUNCH_AGENTS_DIR", agents_dir.c_str(), 1);

        expect(!aigirl::is_autostart_enabled(), "fresh LaunchAgents dir must report autostart disabled");

        std::string status;
        expect(aigirl::set_autostart_enabled(true, &status), "enabling LaunchAgent autostart must succeed: " + status);
        expect(aigirl::is_autostart_enabled(), "autostart must report enabled after set_autostart_enabled(true)");

        const fs::path plist = agents_dir / "io.aigirl.monitor.plist";
        expect(fs::is_regular_file(plist), "LaunchAgent plist file must be created");
        std::ifstream f(plist);
        std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        expect(content.find("io.aigirl.monitor") != std::string::npos, "LaunchAgent label missing");
        expect(content.find("ProgramArguments") != std::string::npos, "LaunchAgent ProgramArguments missing");

        expect(aigirl::set_autostart_enabled(false, &status), "disabling LaunchAgent autostart must succeed: " + status);
        expect(!aigirl::is_autostart_enabled(), "autostart must report disabled after set_autostart_enabled(false)");
        expect(!fs::exists(plist), "LaunchAgent plist file must be removed when disabled");
#else
        setenv("XDG_CONFIG_HOME", root.c_str(), 1);
        setenv("AIGIRL_AUTOSTART_XDG_ONLY", "1", 1);

        expect(!aigirl::is_autostart_enabled(), "fresh XDG_CONFIG_HOME must report autostart disabled");

        std::string status;
        expect(aigirl::set_autostart_enabled(true, &status), "enabling XDG autostart must succeed: " + status);
        expect(aigirl::is_autostart_enabled(), "autostart must report enabled after set_autostart_enabled(true)");

        const fs::path desktop = root / "autostart" / "aigirl-monitor.desktop";
        expect(fs::is_regular_file(desktop), "XDG autostart .desktop file must be created");
        std::ifstream f(desktop);
        std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        expect(content.find("[Desktop Entry]") != std::string::npos, "desktop entry header missing");
        expect(content.find("Exec=") != std::string::npos, "desktop entry Exec= missing");

        expect(aigirl::set_autostart_enabled(false, &status), "disabling XDG autostart must succeed: " + status);
        expect(!aigirl::is_autostart_enabled(), "autostart must report disabled after set_autostart_enabled(false)");
        expect(!fs::exists(desktop), "XDG autostart .desktop file must be removed when disabled");
#endif

        // Verify atomic SingleInstanceLock for both ai-girl and aigirl-monitor.
        expect(!aigirl::SingleInstanceLock::is_app_lock_held(), "app lock must start unheld");
        expect(!aigirl::SingleInstanceLock::is_monitor_lock_held(), "monitor lock must start unheld");
        {
            aigirl::SingleInstanceLock app1;
            expect(app1.acquire_app_lock(), "first app lock acquisition must succeed");
            expect(aigirl::SingleInstanceLock::is_app_lock_held(), "app lock must report held");

            aigirl::SingleInstanceLock app2;
            expect(!app2.acquire_app_lock(), "second app lock acquisition must fail while first is held");

            aigirl::SingleInstanceLock mon1;
            expect(mon1.acquire_monitor_lock(), "monitor lock must be independent of app lock");
            expect(aigirl::SingleInstanceLock::is_monitor_lock_held(), "monitor lock must report held");

            aigirl::SingleInstanceLock mon2;
            expect(!mon2.acquire_monitor_lock(), "second monitor lock acquisition must fail while first is held");
        }
        expect(!aigirl::SingleInstanceLock::is_app_lock_held(), "app lock must be released on scope exit");
        expect(!aigirl::SingleInstanceLock::is_monitor_lock_held(), "monitor lock must be released on scope exit");
        {
            aigirl::SingleInstanceLock app3;
            expect(app3.acquire_app_lock(), "re-acquiring app lock after release must succeed");
        }
#endif
        fs::remove_all(root, ec);
        std::cout << "Autostart management checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        fs::remove_all(root, ec);
        std::cerr << e.what() << '\n';
        return 1;
    }
}
