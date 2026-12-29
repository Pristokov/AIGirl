// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "portal_shortcuts.hpp"

#ifdef AIGIRL_HAS_QT_DBUS
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusReply>
#include <QList>
#include <QString>
#include <QTimer>
#include <QVariant>
#include <unistd.h>

namespace {

struct PortalShortcutEntry {
    QString id;
    QVariantMap props;
};

QDBusArgument& operator<<(QDBusArgument& arg, const PortalShortcutEntry& item) {
    arg.beginStructure();
    arg << item.id << item.props;
    arg.endStructure();
    return arg;
}

const QDBusArgument& operator>>(const QDBusArgument& arg, PortalShortcutEntry& item) {
    arg.beginStructure();
    arg >> item.id >> item.props;
    arg.endStructure();
    return arg;
}

constexpr const char* kPortalService = "org.freedesktop.portal.Desktop";
constexpr const char* kPortalPath = "/org/freedesktop/portal/desktop";
constexpr const char* kPortalIface = "org.freedesktop.portal.GlobalShortcuts";
constexpr const char* kPortalRequestIface = "org.freedesktop.portal.Request";
constexpr const char* kPortalSessionIface = "org.freedesktop.portal.Session";
constexpr const char* kShortcutId = "toggle-panel";

void ensure_metatypes_registered() {
    static const bool registered = []() {
        qDBusRegisterMetaType<PortalShortcutEntry>();
        qDBusRegisterMetaType<QList<PortalShortcutEntry>>();
        return true;
    }();
    (void)registered;
}

} // namespace

Q_DECLARE_METATYPE(PortalShortcutEntry)
Q_DECLARE_METATYPE(QList<PortalShortcutEntry>)

namespace aigirl {

PortalShortcuts::PortalShortcuts(QObject* parent) : QObject(parent) {
    ensure_metatypes_registered();
    auto bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        bus.connect(
            QString::fromLatin1(kPortalService),
            QString::fromLatin1(kPortalPath),
            QString::fromLatin1(kPortalIface),
            QStringLiteral("Activated"),
            this,
            SLOT(onActivated(QDBusObjectPath,QString,qulonglong,QVariantMap)));
    }
}

PortalShortcuts::~PortalShortcuts() {
    close_session();
}

bool PortalShortcuts::is_supported() const {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return false;
    auto* iface = bus.interface();
    if (!iface || !iface->isServiceRegistered(QString::fromLatin1(kPortalService))) {
        return false;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QString::fromLatin1(kPortalService),
        QString::fromLatin1(kPortalPath),
        QStringLiteral("org.freedesktop.DBus.Properties"),
        QStringLiteral("Get"));
    msg << QString::fromLatin1(kPortalIface) << QStringLiteral("version");
    QDBusMessage reply = bus.call(msg, QDBus::Block, 250);
    return reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty();
}

QString PortalShortcuts::next_token(const char* prefix) {
    return QStringLiteral("aigirl_%1_%2_%3")
        .arg(QString::fromLatin1(prefix))
        .arg(static_cast<qulonglong>(getpid()))
        .arg(++token_seq_);
}

QString PortalShortcuts::expected_request_path(const QString& token) const {
    QString sender = QDBusConnection::sessionBus().baseService();
    if (sender.startsWith(QLatin1Char(':'))) sender.remove(0, 1);
    sender.replace(QLatin1Char('.'), QLatin1Char('_'));
    return QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
}

void PortalShortcuts::configure(const std::string& preferred_trigger,
                                const std::string& display_combo,
                                bool interactive) {
    preferred_trigger_ = preferred_trigger;
    display_combo_ = display_combo;
    interactive_ = interactive;

    if (preferred_trigger_.empty()) {
        clear();
        return;
    }
    if (!is_supported()) return;

    if (session_handle_.isEmpty()) {
        if (!session_pending_) {
            if (!interactive_) {
                // Defer to the event loop so Qt registers the desktop app ID with host portal first.
                session_pending_ = true;
                QTimer::singleShot(0, this, [this] {
                    session_pending_ = false;
                    if (!preferred_trigger_.empty() && session_handle_.isEmpty()) {
                        start_session();
                    }
                });
            } else {
                start_session();
            }
        }
        return;
    }

    if (interactive_) request_bind_shortcuts();
    else request_list_shortcuts();
}

void PortalShortcuts::clear() {
    preferred_trigger_.clear();
    display_combo_.clear();
    active_trigger_.clear();
    interactive_ = false;
    bound_ = false;
    close_session();
}

void PortalShortcuts::close_session() {
    if (session_handle_.isEmpty()) return;
    auto bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            QString::fromLatin1(kPortalService),
            session_handle_,
            QString::fromLatin1(kPortalSessionIface),
            QStringLiteral("Close"));
        bus.call(msg, QDBus::NoBlock);
    }
    session_handle_.clear();
    session_pending_ = false;
}

void PortalShortcuts::start_session() {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return;

    const QString req_token = next_token("req");
    const QString sess_token = next_token("sess");
    const QString req_path = expected_request_path(req_token);

    bus.connect(
        QString::fromLatin1(kPortalService),
        req_path,
        QString::fromLatin1(kPortalRequestIface),
        QStringLiteral("Response"),
        this,
        SLOT(onCreateSessionResponse(uint,QVariantMap)));

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), req_token);
    options.insert(QStringLiteral("session_handle_token"), sess_token);

    QDBusMessage call = QDBusMessage::createMethodCall(
        QString::fromLatin1(kPortalService),
        QString::fromLatin1(kPortalPath),
        QString::fromLatin1(kPortalIface),
        QStringLiteral("CreateSession"));
    call << options;

    session_pending_ = true;
    QDBusMessage reply = bus.call(call, QDBus::Block, 500);
    if (reply.type() != QDBusMessage::ReplyMessage) {
        session_pending_ = false;
        bus.disconnect(
            QString::fromLatin1(kPortalService),
            req_path,
            QString::fromLatin1(kPortalRequestIface),
            QStringLiteral("Response"),
            this,
            SLOT(onCreateSessionResponse(uint,QVariantMap)));
        return;
    }

    if (!reply.arguments().isEmpty()) {
        const auto actual = qvariant_cast<QDBusObjectPath>(reply.arguments().first()).path();
        if (!actual.isEmpty() && actual != req_path) {
            bus.connect(
                QString::fromLatin1(kPortalService),
                actual,
                QString::fromLatin1(kPortalRequestIface),
                QStringLiteral("Response"),
                this,
                SLOT(onCreateSessionResponse(uint,QVariantMap)));
        }
    }
}

void PortalShortcuts::onCreateSessionResponse(uint response, const QVariantMap& results) {
    session_pending_ = false;
    if (response != 0) return;

    const QString handle = results.value(QStringLiteral("session_handle")).toString();
    if (handle.isEmpty()) return;
    session_handle_ = handle;

    if (preferred_trigger_.empty()) {
        close_session();
        return;
    }
    if (interactive_) request_bind_shortcuts();
    else request_list_shortcuts();
}

void PortalShortcuts::request_list_shortcuts() {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected() || session_handle_.isEmpty()) return;

    const QString req_token = next_token("list");
    const QString req_path = expected_request_path(req_token);

    bus.connect(
        QString::fromLatin1(kPortalService),
        req_path,
        QString::fromLatin1(kPortalRequestIface),
        QStringLiteral("Response"),
        this,
        SLOT(onListShortcutsResponse(uint,QVariantMap)));

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), req_token);

    QDBusMessage call = QDBusMessage::createMethodCall(
        QString::fromLatin1(kPortalService),
        QString::fromLatin1(kPortalPath),
        QString::fromLatin1(kPortalIface),
        QStringLiteral("ListShortcuts"));
    call << QVariant::fromValue(QDBusObjectPath(session_handle_)) << options;
    bus.call(call, QDBus::NoBlock);
}

void PortalShortcuts::request_bind_shortcuts() {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected() || session_handle_.isEmpty()) return;

    const QString req_token = next_token("bind");
    const QString req_path = expected_request_path(req_token);

    bus.connect(
        QString::fromLatin1(kPortalService),
        req_path,
        QString::fromLatin1(kPortalRequestIface),
        QStringLiteral("Response"),
        this,
        SLOT(onBindShortcutsResponse(uint,QVariantMap)));

    PortalShortcutEntry entry;
    entry.id = QString::fromLatin1(kShortcutId);
    entry.props.insert(QStringLiteral("description"), QStringLiteral("Открыть или скрыть панель AIGirl"));
    if (!preferred_trigger_.empty()) {
        entry.props.insert(QStringLiteral("preferred_trigger"), QString::fromStdString(preferred_trigger_));
    }
    QList<PortalShortcutEntry> shortcuts;
    shortcuts.append(entry);

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), req_token);

    QDBusMessage call = QDBusMessage::createMethodCall(
        QString::fromLatin1(kPortalService),
        QString::fromLatin1(kPortalPath),
        QString::fromLatin1(kPortalIface),
        QStringLiteral("BindShortcuts"));
    call << QVariant::fromValue(QDBusObjectPath(session_handle_))
         << QVariant::fromValue(shortcuts)
         << QString()
         << options;
    bus.call(call, QDBus::NoBlock);
}

bool PortalShortcuts::extract_bound_trigger(const QVariantMap& results, std::string& out_trigger) const {
    out_trigger.clear();
    const auto it = results.find(QStringLiteral("shortcuts"));
    if (it == results.end()) return false;

    QList<PortalShortcutEntry> list;
    if (it.value().canConvert<QDBusArgument>()) {
        const QDBusArgument arg = it.value().value<QDBusArgument>();
        arg >> list;
    } else if (it.value().canConvert<QList<PortalShortcutEntry>>()) {
        list = it.value().value<QList<PortalShortcutEntry>>();
    }
    for (const auto& item : list) {
        if (item.id == QLatin1String(kShortcutId)) {
            const QString desc = item.props.value(QStringLiteral("trigger_description")).toString();
            if (!desc.isEmpty()) {
                out_trigger = desc.toStdString();
                return true;
            }
            return true;
        }
    }
    return false;
}

void PortalShortcuts::onListShortcutsResponse(uint response, const QVariantMap& results) {
    if (response != 0) return;
    std::string trigger;
    if (extract_bound_trigger(results, trigger)) {
        bound_ = true;
        active_trigger_ = !trigger.empty() ? trigger : display_combo_;
        emit_status("Горячая клавиша активна (XDG Portal) · " + active_trigger_);
    } else {
        bound_ = false;
        emit_status("Нажмите «Сохранить», чтобы привязать клавишу через XDG Portal.");
    }
}

void PortalShortcuts::onBindShortcutsResponse(uint response, const QVariantMap& results) {
    if (response != 0) {
        bound_ = false;
        emit_status("Назначение глобальной клавиши отменено в системе.");
        return;
    }
    std::string trigger;
    if (extract_bound_trigger(results, trigger)) {
        bound_ = true;
        active_trigger_ = !trigger.empty() ? trigger : display_combo_;
        emit_status("Горячая клавиша активна (XDG Portal) · " + active_trigger_);
    } else {
        bound_ = true;
        active_trigger_ = display_combo_;
        emit_status("Горячая клавиша активна (XDG Portal) · " + active_trigger_);
    }
}

void PortalShortcuts::onActivated(const QDBusObjectPath& session_handle,
                                  const QString& shortcut_id,
                                  qulonglong,
                                  const QVariantMap&) {
    if (session_handle.path() != session_handle_) return;
    if (shortcut_id == QLatin1String(kShortcutId) && on_activated_) {
        on_activated_();
    }
}

void PortalShortcuts::emit_status(const std::string& status) {
    if (on_status_changed_) on_status_changed_(status);
}

} // namespace aigirl
#endif
