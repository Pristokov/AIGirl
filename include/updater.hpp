// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <nlohmann/json.hpp>

class QNetworkAccessManager;
class QNetworkReply;
class QFile;

namespace aigirl {

struct ReleaseAsset {
    std::string name;
    std::string api_url;
    std::string browser_url;
    std::int64_t size{0};
};

struct UpdateState {
    enum class Phase {
        Idle,
        Checking,
        UpToDate,
        Available,
        Downloading,
        Installing,
        Error
    };

    Phase phase{Phase::Idle};
    std::string repo;
    std::string current_version;
    std::string latest_version;
    std::string release_notes;
    std::string asset_name;
    std::string asset_api_url;
    std::string asset_browser_url;
    std::string checksum_api_url;
    std::int64_t asset_size{0};
    std::int64_t bytes_received{0};
    double download_progress{0.0};
    std::string status_message;
    std::string error_message;
    std::string auth_source;

    bool has_update() const {
        return phase == Phase::Available || phase == Phase::Downloading || phase == Phase::Installing;
    }
    bool is_busy() const {
        return phase == Phase::Checking || phase == Phase::Downloading || phase == Phase::Installing;
    }
};

class UpdateManager : public QObject {
public:
    explicit UpdateManager(std::string current_version,
                           std::string repo = "Pristokov/AIGirl",
                           QObject* parent = nullptr);
    ~UpdateManager() override;

    void configure(std::string repo, std::string token, bool auto_check);
    void start_periodic_checks();

    void check_for_updates(bool silent = false);
    void download_and_install();

    const UpdateState& state() const { return state_; }
    std::function<void()> on_changed;
    std::function<void()> on_request_quit;
    std::function<bool()> should_relaunch_welcome;

    // Pure helpers (unit-tested).
    static int compare_versions(std::string_view lhs, std::string_view rhs);
    static std::optional<ReleaseAsset> pick_platform_asset(const nlohmann::json& release_json,
                                                           std::string_view platform_os,
                                                           std::string_view arch,
                                                           std::string* out_checksum_api_url = nullptr);
    static std::optional<std::string> parse_sha256_for_asset(const std::string& sha256sums_text,
                                                             std::string_view asset_name);

private:
    void set_state_changed();
    void resolve_token_async(std::function<void(std::string token, std::string source)> done);
    void send_latest_release_request(bool silent, const std::string& token, const std::string& source);
    void start_checksum_then_asset_download(const std::string& token);
    void start_asset_download(const std::string& token, const std::optional<std::string>& expected_sha256);
    void launch_installer(const std::string& file_path);
    void abort_active_reply();

    std::string repo_;
    std::string config_token_;
    std::string cached_gh_token_;
    bool gh_token_probed_{false};
    bool auto_check_{true};

    UpdateState state_;
    QNetworkAccessManager* nam_{nullptr};
    QPointer<QNetworkReply> active_reply_;
    QFile* download_file_{nullptr};
    QTimer* startup_timer_{nullptr};
    QTimer* periodic_timer_{nullptr};
    std::int64_t last_progress_notify_ms_{0};
};

} // namespace aigirl
