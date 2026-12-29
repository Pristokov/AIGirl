// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <functional>
#include <string>

#ifdef AIGIRL_HAS_QT_DBUS
#include <QDBusObjectPath>
#include <QObject>
#include <QVariantMap>
#endif

namespace aigirl {

#ifdef AIGIRL_HAS_QT_DBUS
class PortalShortcuts : public QObject {
    Q_OBJECT
public:
    explicit PortalShortcuts(QObject* parent = nullptr);
    ~PortalShortcuts() override;

    bool is_supported() const;
    bool is_bound() const { return bound_; }
    std::string active_trigger() const { return active_trigger_; }

    void set_on_activated(std::function<void()> cb) { on_activated_ = std::move(cb); }
    void set_on_status_changed(std::function<void(const std::string&)> cb) { on_status_changed_ = std::move(cb); }

    // Configure the portal shortcut. When interactive is false (startup), only reattaches
    // an already-granted binding via ListShortcuts without popping a system consent dialog.
    // When interactive is true (user clicked Save), calls BindShortcuts.
    void configure(const std::string& preferred_trigger, const std::string& display_combo, bool interactive);
    void clear();

private Q_SLOTS:
    void onCreateSessionResponse(uint response, const QVariantMap& results);
    void onListShortcutsResponse(uint response, const QVariantMap& results);
    void onBindShortcutsResponse(uint response, const QVariantMap& results);
    void onActivated(const QDBusObjectPath& session_handle,
                     const QString& shortcut_id,
                     qulonglong timestamp,
                     const QVariantMap& options);

private:
    QString next_token(const char* prefix);
    QString expected_request_path(const QString& token) const;
    void start_session();
    void request_list_shortcuts();
    void request_bind_shortcuts();
    void close_session();
    void emit_status(const std::string& status);
    bool extract_bound_trigger(const QVariantMap& results, std::string& out_trigger) const;

    std::function<void()> on_activated_;
    std::function<void(const std::string&)> on_status_changed_;
    QString session_handle_;
    std::string preferred_trigger_;
    std::string display_combo_;
    std::string active_trigger_;
    bool interactive_{false};
    bool bound_{false};
    bool session_pending_{false};
    unsigned token_seq_{0};
};
#else
class PortalShortcuts {
public:
    bool is_supported() const { return false; }
    bool is_bound() const { return false; }
    std::string active_trigger() const { return {}; }
    void set_on_activated(std::function<void()>) {}
    void set_on_status_changed(std::function<void(const std::string&)>) {}
    void configure(const std::string&, const std::string&, bool) {}
    void clear() {}
};
#endif

} // namespace aigirl
