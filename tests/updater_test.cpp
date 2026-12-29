#include "updater.hpp"

#include <iostream>
#include <stdexcept>

int main() {
    auto expect = [](bool cond, const char* msg) {
        if (!cond) throw std::runtime_error(msg);
    };

    try {
        // Numeric version comparisons including two-digit patch (0.1.10-CB > 0.1.9-CB)
        expect(aigirl::UpdateManager::compare_versions("v0.1.10-CB", "v0.1.9-CB") > 0, "0.1.10 > 0.1.9");
        expect(aigirl::UpdateManager::compare_versions("0.1.9-CB", "v0.1.10-CB") < 0, "0.1.9 < 0.1.10");
        expect(aigirl::UpdateManager::compare_versions("v0.1.10-CB", "0.1.10-CB") == 0, "equal with/without v");
        expect(aigirl::UpdateManager::compare_versions("v0.2.0-CB", "v0.1.99-CB") > 0, "0.2.0 > 0.1.99");
        expect(aigirl::UpdateManager::compare_versions("v0.1.10-beta.1", "v0.1.10-CB") < 0, "beta < release");
        expect(aigirl::UpdateManager::compare_versions("v0.1.1-OB", "v0.1.0-OB") > 0, "0.1.1-OB > 0.1.0-OB");
        expect(aigirl::UpdateManager::compare_versions("v0.1.0-OB", "0.1.0-OB") == 0, "equal OB with/without v");

        const nlohmann::json release = {
            {"tag_name", "v0.1.11-CB"},
            {"assets", nlohmann::json::array({
                {{"name", "SHA256SUMS"},
                 {"url", "https://api.github.com/repos/Pristokov/AIGirl/releases/assets/1"},
                 {"size", 206}},
                {{"name", "aigirl-0.1.11-CB-linux-x86_64.tar.gz"},
                 {"url", "https://api.github.com/repos/Pristokov/AIGirl/releases/assets/2"},
                 {"size", 160000000}},
                {{"name", "AIGirl-0.1.11-CB-windows-x64-Setup.exe"},
                 {"url", "https://api.github.com/repos/Pristokov/AIGirl/releases/assets/3"},
                 {"size", 188000000}}
            })}
        };

        std::string checksum_url;
        const auto win_asset = aigirl::UpdateManager::pick_platform_asset(release, "windows", "x86_64", &checksum_url);
        expect(win_asset.has_value() && win_asset->name == "AIGirl-0.1.11-CB-windows-x64-Setup.exe",
               "pick Windows installer asset");
        expect(checksum_url == "https://api.github.com/repos/Pristokov/AIGirl/releases/assets/1",
               "capture SHA256SUMS asset URL");

        const auto lin_asset = aigirl::UpdateManager::pick_platform_asset(release, "linux", "x86_64", &checksum_url);
        expect(lin_asset.has_value() && lin_asset->name == "aigirl-0.1.11-CB-linux-x86_64.tar.gz",
               "pick Linux tar.gz asset");

        const std::string sums =
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  aigirl-0.1.11-CB-linux-x86_64.tar.gz\n"
            "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210 *AIGirl-0.1.11-CB-windows-x64-Setup.exe\n";
        expect(aigirl::UpdateManager::parse_sha256_for_asset(sums, "aigirl-0.1.11-CB-linux-x86_64.tar.gz") ==
                   "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
               "parse Linux sha256");
        expect(aigirl::UpdateManager::parse_sha256_for_asset(sums, "AIGirl-0.1.11-CB-windows-x64-Setup.exe") ==
                   "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210",
               "parse Windows binary-mode sha256");
        expect(!aigirl::UpdateManager::parse_sha256_for_asset(sums, "missing.exe").has_value(),
               "missing sha256 returns nullopt");

        std::cout << "Updater unit checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
