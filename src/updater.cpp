// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "updater.hpp"
#include "embedded_updater_token.hpp"
#include "platform.hpp"
#include "terminal_log.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <vector>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

#ifdef _WIN32
#include <windows.h>
#endif

namespace aigirl {
namespace {

namespace fs = std::filesystem;

std::string trim_ascii(std::string s) {
    auto not_ws = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_ws));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_ws).base(), s.end());
    return s;
}

std::string lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string current_platform_os() {
#ifdef _WIN32
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

std::string current_arch() {
#if defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#else
    return "x86_64";
#endif
}

struct ParsedVersion {
    std::vector<int> nums;
    std::string prerelease; // empty = stable; "-CB" is treated as release channel tag, not prerelease
};

ParsedVersion parse_version(std::string_view raw) {
    std::string s = trim_ascii(std::string(raw));
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(s.begin());
    const auto plus = s.find('+');
    if (plus != std::string::npos) s.resize(plus);

    std::string core = s;
    std::string suffix;
    if (const auto dash = s.find('-'); dash != std::string::npos) {
        core = s.substr(0, dash);
        suffix = lower_ascii(s.substr(dash + 1));
    }

    ParsedVersion out;
    std::stringstream ss(core);
    std::string part;
    while (std::getline(ss, part, '.')) {
        int val = 0;
        bool any_digit = false;
        for (unsigned char c : part) {
            if (!std::isdigit(c)) break;
            val = val * 10 + (c - '0');
            any_digit = true;
        }
        out.nums.push_back(any_digit ? val : 0);
    }
    while (out.nums.size() < 3) out.nums.push_back(0);

    // Treat release-channel suffixes like "ob" (Open Beta) / "cb" (Closed Beta) as non-prerelease;
    // genuine alpha/beta/rc tags sort lower than final.
    if (suffix == "alpha" || suffix == "beta" || suffix == "rc" ||
        suffix.starts_with("alpha.") || suffix.starts_with("beta.") || suffix.starts_with("rc.") ||
        suffix.starts_with("pre")) {
        out.prerelease = suffix;
    }
    return out;
}

std::string env_github_token() {
    for (const char* name : {"AIGIRL_GITHUB_TOKEN", "GITHUB_TOKEN"}) {
        if (const char* v = std::getenv(name); v && *v) {
            auto cleaned = trim_ascii(v);
            if (!cleaned.empty()) return cleaned;
        }
    }
    return {};
}

std::string default_update_repo() {
    if (const char* env = std::getenv("AIGIRL_UPDATE_REPO"); env && *env) {
        auto cleaned = trim_ascii(env);
        if (!cleaned.empty()) return cleaned;
    }
    return "Pristokov/AIGirl";
}

std::string sanitize_asset_filename(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (unsigned char c : name) {
        if (std::isalnum(c) || c == '.' || c == '-' || c == '_') out.push_back(static_cast<char>(c));
    }
    return out.empty() ? "aigirl-update.bin" : out;
}

std::string compute_file_sha256(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&f)) return {};
    return hash.result().toHex().toStdString();
}

qint64 now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

#if !defined(_WIN32) && !defined(__APPLE__)
QString sh_quote(const QString& s) {
    QString out = s;
    out.replace('\'', QStringLiteral("'\\''"));
    return QLatin1Char('\'') + out + QLatin1Char('\'');
}
#endif

} // namespace

UpdateManager::UpdateManager(std::string current_version, std::string repo, QObject* parent)
    : QObject(parent),
      repo_(repo.empty() ? default_update_repo() : std::move(repo)),
      nam_(new QNetworkAccessManager(this)),
      startup_timer_(new QTimer(this)),
      periodic_timer_(new QTimer(this)) {
    state_.repo = repo_;
    state_.current_version = std::move(current_version);
    state_.status_message = "Проверка обновлений ещё не выполнялась";

    startup_timer_->setSingleShot(true);
    connect(startup_timer_, &QTimer::timeout, this, [this] {
        if (auto_check_) check_for_updates(true);
    });

    periodic_timer_->setInterval(6 * 60 * 60 * 1000); // 6 hours
    connect(periodic_timer_, &QTimer::timeout, this, [this] {
        if (auto_check_) check_for_updates(true);
    });
}

UpdateManager::~UpdateManager() {
    abort_active_reply();
    if (download_file_) {
        download_file_->close();
        delete download_file_;
        download_file_ = nullptr;
    }
}

void UpdateManager::configure(std::string repo, std::string token, bool auto_check) {
    const std::string resolved_repo = trim_ascii(repo).empty() ? default_update_repo() : trim_ascii(repo);
    const std::string cleaned_token = trim_ascii(std::move(token));
    if (cleaned_token != config_token_) {
        // Re-check auth if user added/changed token.
        if (!cleaned_token.empty()) cached_gh_token_.clear();
    }
    repo_ = resolved_repo;
    config_token_ = cleaned_token;
    auto_check_ = auto_check;
    state_.repo = repo_;
}

void UpdateManager::start_periodic_checks() {
    if (!auto_check_) {
        startup_timer_->stop();
        periodic_timer_->stop();
        return;
    }
    if (!startup_timer_->isActive() && state_.phase == UpdateState::Phase::Idle) {
        startup_timer_->start(4000);
    }
    if (!periodic_timer_->isActive()) {
        periodic_timer_->start();
    }
}

int UpdateManager::compare_versions(std::string_view lhs, std::string_view rhs) {
    const auto a = parse_version(lhs);
    const auto b = parse_version(rhs);
    const size_t n = std::max(a.nums.size(), b.nums.size());
    for (size_t i = 0; i < n; ++i) {
        const int av = i < a.nums.size() ? a.nums[i] : 0;
        const int bv = i < b.nums.size() ? b.nums[i] : 0;
        if (av != bv) return av < bv ? -1 : 1;
    }
    if (a.prerelease == b.prerelease) return 0;
    if (a.prerelease.empty()) return 1;
    if (b.prerelease.empty()) return -1;
    return a.prerelease < b.prerelease ? -1 : 1;
}

std::optional<ReleaseAsset> UpdateManager::pick_platform_asset(const nlohmann::json& release_json,
                                                               std::string_view platform_os,
                                                               std::string_view arch,
                                                               std::string* out_checksum_api_url) {
    if (out_checksum_api_url) out_checksum_api_url->clear();
    if (!release_json.is_object() || !release_json.contains("assets") || !release_json["assets"].is_array()) {
        return std::nullopt;
    }

    std::optional<ReleaseAsset> best;
    int best_score = -1;
    const std::string arch_l = lower_ascii(std::string(arch));

    for (const auto& item : release_json["assets"]) {
        if (!item.is_object()) continue;
        const std::string name = item.value("name", "");
        const std::string api_url = item.value("url", "");
        const std::string browser_url = item.value("browser_download_url", "");
        const std::int64_t size = item.value("size", std::int64_t{0});
        if (name.empty() || (api_url.empty() && browser_url.empty())) continue;

        const std::string low = lower_ascii(name);
        if (low == "sha256sums" || low == "sha256sums.txt") {
            if (out_checksum_api_url) *out_checksum_api_url = api_url.empty() ? browser_url : api_url;
            continue;
        }

        int score = -1;
        if (platform_os == "windows") {
            if (low.ends_with("windows-x64-setup.exe")) score = 100;
            else if (low.find("windows") != std::string::npos && low.ends_with("setup.exe")) score = 80;
            else if (low.find("win") != std::string::npos && low.ends_with(".exe")) score = 60;
        } else if (platform_os == "linux") {
            if (low.ends_with("linux-" + arch_l + ".tar.gz")) score = 100;
            else if (low.ends_with("linux-x86_64.tar.gz") && arch_l == "x86_64") score = 95;
            else if (low.find("linux") != std::string::npos && low.ends_with(".tar.gz")) score = 70;
        } else if (platform_os == "macos") {
            if (low.ends_with(".dmg")) score = 80;
        }

        if (score > best_score) {
            best_score = score;
            best = ReleaseAsset{name, api_url, browser_url, size};
        }
    }
    return best;
}

std::optional<std::string> UpdateManager::parse_sha256_for_asset(const std::string& sha256sums_text,
                                                                 std::string_view asset_name) {
    if (asset_name.empty()) return std::nullopt;
    std::istringstream ss(sha256sums_text);
    std::string line;
    while (std::getline(ss, line)) {
        line = trim_ascii(std::move(line));
        if (line.size() < 66) continue;
        std::string hash = lower_ascii(line.substr(0, 64));
        if (!std::all_of(hash.begin(), hash.end(), [](unsigned char c) { return std::isxdigit(c); })) {
            continue;
        }
        std::string rest = trim_ascii(line.substr(64));
        if (!rest.empty() && rest[0] == '*') rest = trim_ascii(rest.substr(1));
        if (rest == asset_name || fs::path(rest).filename().string() == asset_name) {
            return hash;
        }
    }
    return std::nullopt;
}

void UpdateManager::set_state_changed() {
    if (on_changed) on_changed();
}

void UpdateManager::abort_active_reply() {
    if (active_reply_) {
        active_reply_->disconnect(this);
        active_reply_->abort();
        active_reply_->deleteLater();
        active_reply_ = nullptr;
    }
}

void UpdateManager::resolve_token_async(std::function<void(std::string token, std::string source)> done) {
    if (!config_token_.empty()) {
        done(config_token_, "config");
        return;
    }
    if (std::string env_tok = env_github_token(); !env_tok.empty()) {
        done(std::move(env_tok), "env");
        return;
    }
    if (lower_ascii(repo_) == "pristokov/aigirl") {
        std::string embedded = trim_ascii(embedded::updater_token());
        if (!embedded.empty()) {
            done(std::move(embedded), "builtin");
            return;
        }
    }
    if (gh_token_probed_) {
        done(cached_gh_token_, cached_gh_token_.empty() ? "none" : "gh");
        return;
    }

    auto* proc = new QProcess(this);
#ifdef _WIN32
    proc->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->flags |= CREATE_NO_WINDOW;
    });
#endif
    auto finished_once = std::make_shared<bool>(false);
    auto* timeout = new QTimer(proc);
    timeout->setSingleShot(true);

    auto complete = [this, proc, timeout, finished_once, done = std::move(done)](const std::string& tok) {
        if (*finished_once) return;
        *finished_once = true;
        timeout->stop();
        gh_token_probed_ = true;
        cached_gh_token_ = tok;
        proc->deleteLater();
        done(cached_gh_token_, cached_gh_token_.empty() ? "none" : "gh");
    };

    connect(timeout, &QTimer::timeout, proc, [proc, complete]() {
        proc->kill();
        complete({});
    });
    connect(proc, &QProcess::errorOccurred, this, [complete](QProcess::ProcessError) {
        complete({});
    });
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [proc, complete](int exit_code, QProcess::ExitStatus status) {
                if (status == QProcess::NormalExit && exit_code == 0) {
                    const std::string tok = trim_ascii(proc->readAllStandardOutput().toStdString());
                    complete(tok);
                } else {
                    complete({});
                }
            });

    timeout->start(2500);
    proc->start(QStringLiteral("gh"), {QStringLiteral("auth"), QStringLiteral("token")});
}

void UpdateManager::check_for_updates(bool silent) {
    if (state_.is_busy()) return;
    if (repo_.find('/') == std::string::npos) {
        state_.phase = UpdateState::Phase::Error;
        state_.error_message = "Некорректный репозиторий обновлений";
        state_.status_message = state_.error_message;
        set_state_changed();
        return;
    }

    state_.phase = UpdateState::Phase::Checking;
    state_.error_message.clear();
    state_.status_message = "Проверка обновлений...";
    set_state_changed();

    resolve_token_async([this, silent](std::string token, std::string source) {
        send_latest_release_request(silent, token, source);
    });
}

void UpdateManager::send_latest_release_request(bool silent, const std::string& token, const std::string& source) {
    abort_active_reply();
    state_.auth_source = source;

    const QString url_str = QString::fromStdString("https://api.github.com/repos/" + repo_ + "/releases/latest");
    QNetworkRequest req{QUrl(url_str)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(15000);
    req.setRawHeader("Accept", "application/vnd.github+json");
    req.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    req.setRawHeader("User-Agent", QByteArray::fromStdString("AIGirl/" + state_.current_version));
    if (!token.empty()) {
        req.setRawHeader("Authorization", QByteArray::fromStdString("Bearer " + token));
    }

    QNetworkReply* reply = nam_->get(req);
    active_reply_ = reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply, silent, has_token = !token.empty()] {
        if (active_reply_ == reply) active_reply_ = nullptr;
        reply->deleteLater();

        const int http_status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto body = reply->readAll();

        if (reply->error() != QNetworkReply::NoError) {
            if (http_status == 404) {
                state_.phase = UpdateState::Phase::Error;
                state_.error_message = "Релизы в репозитории " + repo_ + " пока не найдены (HTTP 404).";
            } else if (http_status == 401 || http_status == 403) {
                state_.phase = UpdateState::Phase::Error;
                if (!has_token) {
                    state_.error_message = "Доступ к GitHub API ограничен (HTTP " + std::to_string(http_status) +
                                           "). Повторите попытку позже.";
                } else {
                    state_.error_message = "Токен GitHub отклонён или нет доступа к " + repo_ + " (HTTP " +
                                           std::to_string(http_status) + ").";
                }
            } else {
                state_.phase = UpdateState::Phase::Error;
                state_.error_message = "Не удалось проверить обновления: " + reply->errorString().toStdString();
            }
            state_.status_message = state_.error_message;
            if (!silent) {
                terminal_log("WARN", "UPDATER", state_.error_message);
            }
            set_state_changed();
            return;
        }

        const auto parsed = nlohmann::json::parse(body.begin(), body.end(), nullptr, false);
        if (!parsed.is_object()) {
            state_.phase = UpdateState::Phase::Error;
            state_.error_message = "Некорректный ответ GitHub API";
            state_.status_message = state_.error_message;
            set_state_changed();
            return;
        }

        const std::string tag = parsed.value("tag_name", "");
        if (tag.empty()) {
            state_.phase = UpdateState::Phase::UpToDate;
            state_.status_message = "Релизов пока нет";
            set_state_changed();
            return;
        }

        state_.latest_version = tag;
        state_.release_notes = parsed.value("body", "");
        if (state_.release_notes.size() > 600) state_.release_notes.resize(600);

        if (compare_versions(tag, state_.current_version) > 0) {
            std::string checksum_url;
            const auto asset = pick_platform_asset(parsed, current_platform_os(), current_arch(), &checksum_url);
            if (!asset) {
                state_.phase = UpdateState::Phase::Error;
                state_.error_message = "Найдена версия " + tag + ", но пакет для этой системы не приложен.";
                state_.status_message = state_.error_message;
                set_state_changed();
                return;
            }
            state_.asset_name = asset->name;
            state_.asset_api_url = asset->api_url.empty() ? asset->browser_url : asset->api_url;
            state_.asset_browser_url = asset->browser_url;
            state_.checksum_api_url = checksum_url;
            state_.asset_size = asset->size;
            state_.bytes_received = 0;
            state_.download_progress = 0.0;
            state_.phase = UpdateState::Phase::Available;
            state_.error_message.clear();
            state_.status_message = "Доступно обновление " + tag;
            terminal_log("INFO", "UPDATER", "update available: " + state_.current_version + " -> " + tag +
                         " (" + state_.asset_name + ")");
        } else {
            state_.phase = UpdateState::Phase::UpToDate;
            state_.asset_name.clear();
            state_.asset_api_url.clear();
            state_.checksum_api_url.clear();
            state_.error_message.clear();
            state_.status_message = "Установлена последняя версия (" + state_.current_version + ")";
        }
        set_state_changed();
    });
}

void UpdateManager::download_and_install() {
    if (state_.phase != UpdateState::Phase::Available || state_.asset_api_url.empty()) return;

    state_.phase = UpdateState::Phase::Downloading;
    state_.bytes_received = 0;
    state_.download_progress = 0.0;
    state_.error_message.clear();
    state_.status_message = "Загрузка " + state_.latest_version + "...";
    set_state_changed();

    resolve_token_async([this](std::string token, std::string source) {
        state_.auth_source = source;
        start_checksum_then_asset_download(token);
    });
}

void UpdateManager::start_checksum_then_asset_download(const std::string& token) {
    if (state_.checksum_api_url.empty()) {
        start_asset_download(token, std::nullopt);
        return;
    }

    QNetworkRequest req{QUrl(QString::fromStdString(state_.checksum_api_url))};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(15000);
    req.setRawHeader("Accept", "application/octet-stream");
    req.setRawHeader("User-Agent", QByteArray::fromStdString("AIGirl/" + state_.current_version));
    if (!token.empty()) {
        req.setRawHeader("Authorization", QByteArray::fromStdString("Bearer " + token));
    }

    QNetworkReply* reply = nam_->get(req);
    active_reply_ = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, token] {
        if (active_reply_ == reply) active_reply_ = nullptr;
        const std::string text = (reply->error() == QNetworkReply::NoError)
            ? reply->readAll().toStdString()
            : std::string{};
        reply->deleteLater();
        const auto expected = parse_sha256_for_asset(text, state_.asset_name);
        start_asset_download(token, expected);
    });
}

void UpdateManager::start_asset_download(const std::string& token,
                                         const std::optional<std::string>& expected_sha256) {
    abort_active_reply();
    if (download_file_) {
        download_file_->close();
        delete download_file_;
        download_file_ = nullptr;
    }

    const QString temp_base = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    const QString update_dir = temp_base + QStringLiteral("/aigirl-update");
    QDir().mkpath(update_dir);
    const QString target_path = update_dir + QLatin1Char('/') +
                                QString::fromStdString(sanitize_asset_filename(state_.asset_name));
    QFile::remove(target_path);

    auto* out = new QFile(target_path, this);
    if (!out->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        delete out;
        state_.phase = UpdateState::Phase::Error;
        state_.error_message = "Не удалось создать временный файл для загрузки обновления.";
        state_.status_message = state_.error_message;
        set_state_changed();
        return;
    }
    download_file_ = out;
    last_progress_notify_ms_ = now_ms();

    const std::string download_url =
        (token.empty() && !state_.asset_browser_url.empty()) ? state_.asset_browser_url : state_.asset_api_url;
    QNetworkRequest req{QUrl(QString::fromStdString(download_url))};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(120000);
    if (!token.empty() || download_url == state_.asset_api_url) {
        req.setRawHeader("Accept", "application/octet-stream");
    }
    req.setRawHeader("User-Agent", QByteArray::fromStdString("AIGirl/" + state_.current_version));
    if (!token.empty()) {
        req.setRawHeader("Authorization", QByteArray::fromStdString("Bearer " + token));
    }

    QNetworkReply* reply = nam_->get(req);
    active_reply_ = reply;

    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        if (download_file_) {
            download_file_->write(reply->readAll());
        }
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        state_.bytes_received = received;
        const qint64 denom = total > 0 ? total : state_.asset_size;
        if (denom > 0) {
            state_.download_progress = std::clamp(static_cast<double>(received) / static_cast<double>(denom), 0.0, 1.0);
            const int pct = static_cast<int>(state_.download_progress * 100.0);
            state_.status_message = "Загрузка " + state_.latest_version + ": " + std::to_string(pct) + "%";
        }
        const qint64 t = now_ms();
        if (t - last_progress_notify_ms_ >= 100 || (denom > 0 && received >= denom)) {
            last_progress_notify_ms_ = t;
            set_state_changed();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, target_path, expected_sha256] {
        if (active_reply_ == reply) active_reply_ = nullptr;
        if (download_file_) {
            download_file_->write(reply->readAll());
            download_file_->flush();
            download_file_->close();
            delete download_file_;
            download_file_ = nullptr;
        }
        const auto err = reply->error();
        const auto err_str = reply->errorString().toStdString();
        const int http_status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();

        if (err != QNetworkReply::NoError || QFileInfo(target_path).size() <= 0) {
            QFile::remove(target_path);
            state_.phase = UpdateState::Phase::Available;
            state_.error_message = "Ошибка загрузки (HTTP " + std::to_string(http_status) + "): " + err_str;
            state_.status_message = state_.error_message;
            terminal_log("WARN", "UPDATER", state_.error_message);
            set_state_changed();
            return;
        }

        if (expected_sha256 && !expected_sha256->empty()) {
            const std::string actual = compute_file_sha256(target_path);
            if (actual != *expected_sha256) {
                QFile::remove(target_path);
                state_.phase = UpdateState::Phase::Available;
                state_.error_message = "Контрольная сумма SHA-256 не совпала — загрузка отменена.";
                state_.status_message = state_.error_message;
                terminal_log("ERROR", "UPDATER", "sha256 mismatch for " + state_.asset_name);
                set_state_changed();
                return;
            }
        }

        launch_installer(target_path.toStdString());
    });
}

void UpdateManager::launch_installer(const std::string& file_path) {
    state_.phase = UpdateState::Phase::Installing;
    state_.download_progress = 1.0;
    state_.status_message = "Установка обновления " + state_.latest_version + "...";
    set_state_changed();

#ifdef _WIN32
    const QString exe = QString::fromStdString(file_path);
    const QString update_dir = QFileInfo(exe).absolutePath();
    const QStringList args{
        QStringLiteral("/S"),
        QStringLiteral("/RELAUNCH=1"),
        QStringLiteral("/WELCOME=1")
    };
    if (!QProcess::startDetached(exe, args, update_dir)) {
        state_.phase = UpdateState::Phase::Available;
        state_.error_message = "Не удалось запустить установщик обновления.";
        state_.status_message = state_.error_message;
        set_state_changed();
        return;
    }
    terminal_log("INFO", "UPDATER", "launched Windows silent updater: " + file_path + " (/S /RELAUNCH=1 /WELCOME=1)");
    // NSIS stops monitor + updates files and always relaunches ai-girl.exe --just-updated --welcome.
    // Close shortly after spawning so locks are already released when unpacking finishes.
    QTimer::singleShot(1000, this, [this] {
        if (on_request_quit) on_request_quit();
    });
#elif defined(__APPLE__)
    (void)file_path;
    state_.phase = UpdateState::Phase::Available;
    state_.error_message = "Автоустановка на macOS пока не поддерживается — скачайте DMG вручную.";
    state_.status_message = state_.error_message;
    set_state_changed();
#else
    const QString archive = QString::fromStdString(file_path);
    const QFileInfo archive_info(archive);
    const QString update_dir = archive_info.absolutePath();
    const QString extract_dir = update_dir + QStringLiteral("/extract");
    QDir(extract_dir).removeRecursively();
    QDir().mkpath(extract_dir);

    const int rc = QProcess::execute(QStringLiteral("tar"), {QStringLiteral("-xzf"), archive, QStringLiteral("-C"), extract_dir});
    if (rc != 0) {
        state_.phase = UpdateState::Phase::Available;
        state_.error_message = "Не удалось распаковать архив обновления (tar вернул ошибку).";
        state_.status_message = state_.error_message;
        set_state_changed();
        return;
    }

    QString install_sh;
    const QDir ed(extract_dir);
    for (const auto& entry : ed.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString cand = entry.absoluteFilePath() + QStringLiteral("/install.sh");
        if (QFileInfo::exists(cand)) {
            install_sh = cand;
            break;
        }
    }
    if (install_sh.isEmpty()) {
        state_.phase = UpdateState::Phase::Available;
        state_.error_message = "В архиве обновления не найден install.sh.";
        state_.status_message = state_.error_message;
        set_state_changed();
        return;
    }

    QString prefix_arg;
    const auto exe_path = current_executable_path();
    if (!exe_path.empty()) {
        const fs::path app_root = exe_path.parent_path().parent_path();
        std::error_code ec;
        if (fs::exists(app_root / "VERSION", ec) &&
            app_root != (utf8_to_path(user_home_dir()) / ".local" / "share" / "ai-girl")) {
            prefix_arg = QStringLiteral(" --prefix ") + sh_quote(QString::fromStdString(path_utf8(app_root)));
        }
    }

    const QString log_path = update_dir + QStringLiteral("/update.log");
    const QString cmd = QStringLiteral("cd \"$HOME\" 2>/dev/null || true; sleep 1; bash ") + sh_quote(install_sh) +
                        QStringLiteral(" --update --skip-deps --relaunch --relaunch-welcome") + prefix_arg +
                        QStringLiteral(" >>") + sh_quote(log_path) +
                        QStringLiteral(" 2>&1; rm -rf ") + sh_quote(update_dir);
    if (!QProcess::startDetached(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), cmd})) {
        state_.phase = UpdateState::Phase::Available;
        state_.error_message = "Не удалось запустить установщик обновления.";
        state_.status_message = state_.error_message;
        set_state_changed();
        return;
    }
    terminal_log("INFO", "UPDATER", "launched Linux updater script: " + install_sh.toStdString());
    if (on_request_quit) on_request_quit();
#endif
}

} // namespace aigirl
