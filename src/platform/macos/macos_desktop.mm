// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#ifdef __APPLE__

#include "platform/macos/macos_desktop.hpp"
#include "platform.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unistd.h>
#include <unordered_map>

#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <IOKit/ps/IOPowerSources.h>
#import <IOKit/ps/IOPSKeys.h>
#import <ServiceManagement/ServiceManagement.h>

namespace aigirl {
namespace {

constexpr unsigned kModSuper = 64;
constexpr unsigned kModCtrl = 4;
constexpr unsigned kModAlt = 8;
constexpr unsigned kModShift = 1;

std::string nsstring_to_utf8(NSString* str) {
    if (!str) return {};
    const char* utf8 = [str UTF8String];
    return utf8 ? std::string(utf8) : std::string{};
}

std::string lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

double primary_screen_height() {
    NSArray<NSScreen*>* screens = [NSScreen screens];
    if (screens && [screens count] > 0) {
        return static_cast<double>([screens[0] frame].size.height);
    }
    return 1080.0;
}

int monitor_id_for_cg_rect(const CGRect& rect, const std::vector<HyprMonitorInfo>& mons) {
    if (mons.empty()) return 0;
    const double cx = rect.origin.x + rect.size.width * 0.5;
    const double cy = rect.origin.y + rect.size.height * 0.5;
    for (const auto& m : mons) {
        if (cx >= m.x && cx < m.x + m.width && cy >= m.y && cy < m.y + m.height) {
            return m.id;
        }
    }
    return mons.front().id;
}

bool is_own_process_or_bundle(pid_t pid, const std::string& bundle_id, const std::string& owner_name) {
    if (pid > 0 && pid == getpid()) return true;
    const auto b = lower_ascii(bundle_id);
    const auto n = lower_ascii(owner_name);
    return b == "io.aigirl.app" || b == "com.aigirl.app" ||
           n == "aigirl" || n == "ai-girl";
}

// --- Carbon Global Hotkey state ---
std::mutex g_hotkey_mutex;
EventHotKeyRef g_hotkey_ref = nullptr;
EventHandlerRef g_hotkey_handler = nullptr;
std::atomic<bool> g_hotkey_triggered{false};

OSStatus carbon_hotkey_callback(EventHandlerCallRef, EventRef event, void*) {
    EventHotKeyID hk_id{};
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID,
                          nullptr, sizeof(hk_id), nullptr, &hk_id) == noErr) {
        if (hk_id.signature == 'AGRL' && hk_id.id == 1) {
            g_hotkey_triggered.store(true, std::memory_order_release);
        }
    }
    return noErr;
}

std::optional<UInt32> carbon_keycode_for_token(const std::string& token) {
    if (token.size() == 1) {
        switch (token[0]) {
            case 'A': return kVK_ANSI_A;
            case 'B': return kVK_ANSI_B;
            case 'C': return kVK_ANSI_C;
            case 'D': return kVK_ANSI_D;
            case 'E': return kVK_ANSI_E;
            case 'F': return kVK_ANSI_F;
            case 'G': return kVK_ANSI_G;
            case 'H': return kVK_ANSI_H;
            case 'I': return kVK_ANSI_I;
            case 'J': return kVK_ANSI_J;
            case 'K': return kVK_ANSI_K;
            case 'L': return kVK_ANSI_L;
            case 'M': return kVK_ANSI_M;
            case 'N': return kVK_ANSI_N;
            case 'O': return kVK_ANSI_O;
            case 'P': return kVK_ANSI_P;
            case 'Q': return kVK_ANSI_Q;
            case 'R': return kVK_ANSI_R;
            case 'S': return kVK_ANSI_S;
            case 'T': return kVK_ANSI_T;
            case 'U': return kVK_ANSI_U;
            case 'V': return kVK_ANSI_V;
            case 'W': return kVK_ANSI_W;
            case 'X': return kVK_ANSI_X;
            case 'Y': return kVK_ANSI_Y;
            case 'Z': return kVK_ANSI_Z;
            case '0': return kVK_ANSI_0;
            case '1': return kVK_ANSI_1;
            case '2': return kVK_ANSI_2;
            case '3': return kVK_ANSI_3;
            case '4': return kVK_ANSI_4;
            case '5': return kVK_ANSI_5;
            case '6': return kVK_ANSI_6;
            case '7': return kVK_ANSI_7;
            case '8': return kVK_ANSI_8;
            case '9': return kVK_ANSI_9;
            default: break;
        }
    }
    if (token == "F1") return kVK_F1;
    if (token == "F2") return kVK_F2;
    if (token == "F3") return kVK_F3;
    if (token == "F4") return kVK_F4;
    if (token == "F5") return kVK_F5;
    if (token == "F6") return kVK_F6;
    if (token == "F7") return kVK_F7;
    if (token == "F8") return kVK_F8;
    if (token == "F9") return kVK_F9;
    if (token == "F10") return kVK_F10;
    if (token == "F11") return kVK_F11;
    if (token == "F12") return kVK_F12;
    if (token == "F13") return kVK_F13;
    if (token == "F14") return kVK_F14;
    if (token == "F15") return kVK_F15;
    if (token == "F16") return kVK_F16;
    if (token == "F17") return kVK_F17;
    if (token == "F18") return kVK_F18;
    if (token == "F19") return kVK_F19;
    if (token == "F20") return kVK_F20;
    return std::nullopt;
}

// --- NSWorkspace observer holder ---
struct ObserverState {
    std::mutex mutex;
    std::function<void()> on_sleep;
    std::function<void()> on_wake;
    std::function<void()> on_app_activity;
    std::vector<id> tokens;
};

ObserverState& observer_state() {
    static ObserverState st;
    return st;
}

// --- LaunchAgent helpers ---
constexpr const char* kLaunchAgentLabel = "io.aigirl.monitor";

std::filesystem::path launch_agent_plist_path() {
    if (const char* override_dir = std::getenv("AIGIRL_LAUNCH_AGENTS_DIR"); override_dir && *override_dir) {
        return std::filesystem::path(override_dir) / (std::string(kLaunchAgentLabel) + ".plist");
    }
    return utf8_to_path(user_home_dir()) / "Library" / "LaunchAgents" / (std::string(kLaunchAgentLabel) + ".plist");
}

std::string xml_escape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 16);
    for (char c : input) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

int run_launchctl(NSArray<NSString*>* args) {
    @autoreleasepool {
        NSTask* task = [[NSTask alloc] init];
        task.executableURL = [NSURL fileURLWithPath:@"/bin/launchctl"];
        task.arguments = args;
        task.standardOutput = [NSFileHandle fileHandleWithNullDevice];
        task.standardError = [NSFileHandle fileHandleWithNullDevice];
        NSError* err = nil;
        if (![task launchAndReturnError:&err]) {
            return -1;
        }
        [task waitUntilExit];
        return task.terminationStatus;
    }
}

bool sm_app_service_supported_and_bundled() {
    if (@available(macOS 13.0, *)) {
        return !macos_app_bundle_path().empty();
    }
    return false;
}

} // namespace

std::vector<HyprMonitorInfo> macos_list_monitors() {
    std::vector<HyprMonitorInfo> out;
    @autoreleasepool {
        NSArray<NSScreen*>* screens = [NSScreen screens];
        if (!screens || [screens count] == 0) return out;
        NSScreen* main_screen = [NSScreen mainScreen];
        const double primary_h = static_cast<double>([screens[0] frame].size.height);

        for (NSUInteger i = 0; i < [screens count]; ++i) {
            NSScreen* scr = screens[i];
            const NSRect frame = [scr frame];
            HyprMonitorInfo info;
            info.id = static_cast<int>(i);
            if ([scr respondsToSelector:@selector(localizedName)]) {
                info.name = nsstring_to_utf8([scr localizedName]);
            }
            if (info.name.empty()) {
                info.name = "Display " + std::to_string(i + 1);
            }
            // Convert Cocoa bottom-left origin to Qt/CG top-left origin.
            info.x = static_cast<int>(std::lround(frame.origin.x));
            info.y = static_cast<int>(std::lround(primary_h - (frame.origin.y + frame.size.height)));
            info.width = static_cast<int>(std::lround(frame.size.width));
            info.height = static_cast<int>(std::lround(frame.size.height));
            info.focused = (scr == main_screen);
            out.push_back(std::move(info));
        }
    }
    return out;
}

std::optional<std::pair<int, int>> macos_get_cursor_pos() {
    @autoreleasepool {
        const NSPoint pt = [NSEvent mouseLocation];
        const double primary_h = primary_screen_height();
        const int qx = static_cast<int>(std::lround(pt.x));
        const int qy = static_cast<int>(std::lround(primary_h - pt.y));
        return std::make_pair(qx, qy);
    }
}

std::optional<HyprWindowInfo> macos_get_active_window() {
    @autoreleasepool {
        NSRunningApplication* front = [[NSWorkspace sharedWorkspace] frontmostApplication];
        if (!front) return std::nullopt;
        const pid_t pid = static_cast<pid_t>(front.processIdentifier);
        const std::string bundle_id = nsstring_to_utf8(front.bundleIdentifier);
        const std::string localized = nsstring_to_utf8(front.localizedName);
        if (is_own_process_or_bundle(pid, bundle_id, localized)) {
            return std::nullopt;
        }

        const auto mons = macos_list_monitors();
        HyprWindowInfo info;
        info.pid = pid;
        info.wm_class = !bundle_id.empty() ? bundle_id : localized;
        info.initial_class = !localized.empty() ? localized : bundle_id;
        info.address = "macos:pid:" + std::to_string(pid);
        info.mapped = true;
        info.hidden = front.hidden ? true : false;

        // Enrich with frontmost CGWindow bounds / title (title populated if Screen Recording granted,
        // otherwise gracefully left empty without triggering any OS permission prompt).
        CFArrayRef win_list = CGWindowListCopyWindowInfo(
            kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
            kCGNullWindowID);
        if (win_list) {
            NSArray* windows = (__bridge NSArray*)win_list;
            for (NSDictionary* dict in windows) {
                NSNumber* owner_pid = dict[(id)kCGWindowOwnerPID];
                NSNumber* layer = dict[(id)kCGWindowLayer];
                if (!owner_pid || [owner_pid intValue] != pid) continue;
                if (layer && [layer intValue] != 0) continue;

                NSNumber* win_num = dict[(id)kCGWindowNumber];
                if (win_num) {
                    info.address = "macos:" + std::to_string([win_num unsignedLongLongValue]);
                }
                NSString* win_name = dict[(id)kCGWindowName];
                if (win_name && [win_name length] > 0) {
                    info.title = nsstring_to_utf8(win_name);
                }
                NSDictionary* bounds_dict = dict[(id)kCGWindowBounds];
                CGRect bounds{};
                if (bounds_dict && CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)bounds_dict, &bounds)) {
                    info.monitor_id = monitor_id_for_cg_rect(bounds, mons);
                }
                break;
            }
            CFRelease(win_list);
        }

        if (info.title.empty()) {
            info.title = localized;
        }
        return info.wm_class.empty() ? std::nullopt : std::optional<HyprWindowInfo>(std::move(info));
    }
}

std::vector<HyprWindowInfo> macos_list_windows() {
    std::vector<HyprWindowInfo> out;
    @autoreleasepool {
        const auto mons = macos_list_monitors();
        std::unordered_map<pid_t, std::pair<std::string, std::string>> running_meta;
        for (NSRunningApplication* app in [[NSWorkspace sharedWorkspace] runningApplications]) {
            running_meta[static_cast<pid_t>(app.processIdentifier)] = {
                nsstring_to_utf8(app.bundleIdentifier),
                nsstring_to_utf8(app.localizedName)
            };
        }

        CFArrayRef win_list = CGWindowListCopyWindowInfo(
            kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
            kCGNullWindowID);
        if (!win_list) return out;

        NSArray* windows = (__bridge NSArray*)win_list;
        for (NSDictionary* dict in windows) {
            NSNumber* layer = dict[(id)kCGWindowLayer];
            if (layer && [layer intValue] != 0) continue;

            NSNumber* owner_pid_num = dict[(id)kCGWindowOwnerPID];
            if (!owner_pid_num) continue;
            const pid_t pid = static_cast<pid_t>([owner_pid_num intValue]);
            const std::string owner_name = nsstring_to_utf8(dict[(id)kCGWindowOwnerName]);

            std::string bundle_id;
            std::string localized = owner_name;
            if (auto it = running_meta.find(pid); it != running_meta.end()) {
                bundle_id = it->second.first;
                if (!it->second.second.empty()) localized = it->second.second;
            }
            if (is_own_process_or_bundle(pid, bundle_id, localized)) continue;

            NSDictionary* bounds_dict = dict[(id)kCGWindowBounds];
            CGRect bounds{};
            if (bounds_dict && CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)bounds_dict, &bounds)) {
                if (bounds.size.width < 60.0 || bounds.size.height < 40.0) continue;
            }

            HyprWindowInfo info;
            NSNumber* win_num = dict[(id)kCGWindowNumber];
            info.address = win_num
                ? ("macos:" + std::to_string([win_num unsignedLongLongValue]))
                : ("macos:pid:" + std::to_string(pid));
            info.wm_class = !bundle_id.empty() ? bundle_id : localized;
            info.initial_class = !localized.empty() ? localized : bundle_id;
            info.title = nsstring_to_utf8(dict[(id)kCGWindowName]);
            if (info.title.empty()) info.title = localized;
            info.pid = pid;
            info.monitor_id = monitor_id_for_cg_rect(bounds, mons);
            info.mapped = true;
            info.hidden = false;

            if (!info.wm_class.empty()) {
                out.push_back(std::move(info));
            }
        }
        CFRelease(win_list);
    }
    return out;
}

bool macos_install_hotkey(unsigned modifiers, const std::string& key, std::string& error) {
    std::lock_guard<std::mutex> lock(g_hotkey_mutex);
    error.clear();

    const auto keycode = carbon_keycode_for_token(key);
    if (!keycode) {
        error = "Клавиша не поддерживается на macOS (используйте A–Z, 0–9 или F1–F20).";
        return false;
    }

    UInt32 carbon_mods = 0;
    if (modifiers & kModSuper) carbon_mods |= cmdKey;
    if (modifiers & kModCtrl) carbon_mods |= controlKey;
    if (modifiers & kModAlt) carbon_mods |= optionKey;
    if (modifiers & kModShift) carbon_mods |= shiftKey;
    if (carbon_mods == 0) {
        error = "Укажите модификатор (CMD/SUPER, CTRL, ALT или SHIFT).";
        return false;
    }

    if (g_hotkey_ref) {
        UnregisterEventHotKey(g_hotkey_ref);
        g_hotkey_ref = nullptr;
    }

    if (!g_hotkey_handler) {
        EventTypeSpec spec{};
        spec.eventClass = kEventClassKeyboard;
        spec.eventKind = kEventHotKeyPressed;
        if (InstallApplicationEventHandler(&carbon_hotkey_callback, 1, &spec, nullptr, &g_hotkey_handler) != noErr) {
            error = "Не удалось зарегистрировать обработчик горячих клавиш macOS.";
            return false;
        }
    }

    EventHotKeyID hk_id{};
    hk_id.signature = 'AGRL';
    hk_id.id = 1;
    const OSStatus st = RegisterEventHotKey(*keycode, carbon_mods, hk_id,
                                            GetApplicationEventTarget(), 0, &g_hotkey_ref);
    if (st != noErr) {
        g_hotkey_ref = nullptr;
        error = "Сочетание уже занято в macOS.";
        return false;
    }
    g_hotkey_triggered.store(false, std::memory_order_release);
    return true;
}

void macos_remove_hotkey() {
    std::lock_guard<std::mutex> lock(g_hotkey_mutex);
    if (g_hotkey_ref) {
        UnregisterEventHotKey(g_hotkey_ref);
        g_hotkey_ref = nullptr;
    }
    g_hotkey_triggered.store(false, std::memory_order_release);
}

bool macos_poll_hotkey_triggered() {
    return g_hotkey_triggered.exchange(false, std::memory_order_acq_rel);
}

bool macos_play_sound(const std::string& wav_path) {
    if (wav_path.empty()) return false;
    @autoreleasepool {
        NSString* path = [NSString stringWithUTF8String:wav_path.c_str()];
        if (!path) return false;
        dispatch_async(dispatch_get_main_queue(), ^{
            @autoreleasepool {
                NSSound* snd = [[NSSound alloc] initWithContentsOfFile:path byReference:YES];
                if (snd) {
                    [snd play];
                }
            }
        });
        return true;
    }
}

bool macos_is_autostart_enabled() {
    @autoreleasepool {
        std::error_code ec;
        if (std::filesystem::is_regular_file(launch_agent_plist_path(), ec)) {
            return true;
        }
        if (@available(macOS 13.0, *)) {
            if (!macos_app_bundle_path().empty() &&
                !std::getenv("AIGIRL_LAUNCH_AGENTS_DIR")) {
                SMAppService* service = [SMAppService mainAppService];
                if (service && service.status == SMAppServiceStatusEnabled) {
                    return true;
                }
            }
        }
        return false;
    }
}

bool macos_set_autostart_enabled(bool enabled, const std::string& monitor_exe, std::string* status_out) {
    auto set_status = [&](const std::string& msg) {
        if (status_out) *status_out = msg;
    };
    @autoreleasepool {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path plist = launch_agent_plist_path();
        const bool testing_override = (std::getenv("AIGIRL_LAUNCH_AGENTS_DIR") != nullptr);
        const std::string gui_domain = "gui/" + std::to_string(getuid());

        if (!enabled) {
            if (!testing_override && fs::exists(plist, ec)) {
                run_launchctl(@[@"bootout",
                                [NSString stringWithUTF8String:gui_domain.c_str()],
                                [NSString stringWithUTF8String:plist.c_str()]]);
            }
            fs::remove(plist, ec);

            if (!testing_override) {
                if (@available(macOS 13.0, *)) {
                    if (!macos_app_bundle_path().empty()) {
                        SMAppService* service = [SMAppService mainAppService];
                        if (service && service.status == SMAppServiceStatusEnabled) {
                            NSError* err = nil;
                            [service unregisterAndReturnError:&err];
                        }
                    }
                }
            }
            set_status("Автозапуск отключён.");
            return true;
        }

        if (monitor_exe.empty()) {
            set_status("Не найден исполняемый файл aigirl-monitor.");
            return false;
        }

        // Write LaunchAgent plist so background monitor runs automatically at login on macOS 12–15
        // (and starts immediately without requiring Login Items manual approval).
        fs::create_directories(plist.parent_path(), ec);
        if (ec) {
            set_status("Не удалось создать папку ~/Library/LaunchAgents.");
            return false;
        }

        {
            std::ofstream out(plist, std::ios::trunc);
            if (!out) {
                set_status("Не удалось записать LaunchAgent plist.");
                return false;
            }
            out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                << "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                << "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                << "<plist version=\"1.0\">\n"
                << "<dict>\n"
                << "    <key>Label</key>\n"
                << "    <string>" << kLaunchAgentLabel << "</string>\n"
                << "    <key>ProgramArguments</key>\n"
                << "    <array>\n"
                << "        <string>" << xml_escape(monitor_exe) << "</string>\n"
                << "    </array>\n"
                << "    <key>RunAtLoad</key>\n"
                << "    <true/>\n"
                << "    <key>KeepAlive</key>\n"
                << "    <dict>\n"
                << "        <key>SuccessfulExit</key>\n"
                << "        <false/>\n"
                << "    </dict>\n"
                << "    <key>ProcessType</key>\n"
                << "    <string>Background</string>\n"
                << "    <key>LimitLoadToSessionType</key>\n"
                << "    <string>Aqua</string>\n"
                << "</dict>\n"
                << "</plist>\n";
        }

        if (!testing_override) {
            NSString* domain_ns = [NSString stringWithUTF8String:gui_domain.c_str()];
            NSString* plist_ns = [NSString stringWithUTF8String:plist.c_str()];
            run_launchctl(@[@"bootout", domain_ns, plist_ns]);
            const int rc = run_launchctl(@[@"bootstrap", domain_ns, plist_ns]);
            if (rc != 0) {
                // Fallback for older launchctl behavior if bootstrap reports already-loaded.
                run_launchctl(@[@"load", @"-w", plist_ns]);
            }
        }

        set_status("Автозапуск включён (LaunchAgent).");
        return true;
    }
}

bool macos_is_on_battery() {
    @autoreleasepool {
        CFTypeRef info = IOPSCopyPowerSourcesInfo();
        if (!info) return false;
        CFStringRef type = IOPSGetProvidingPowerSourceType(info);
        bool battery = false;
        if (type && CFStringCompare(type, CFSTR(kIOPSBatteryPowerValue), 0) == kCFCompareEqualTo) {
            battery = true;
        }
        CFRelease(info);
        return battery;
    }
}

void macos_register_system_observers(std::function<void()> on_sleep,
                                     std::function<void()> on_wake,
                                     std::function<void()> on_app_activity) {
    macos_unregister_system_observers();
    @autoreleasepool {
        auto& st = observer_state();
        std::lock_guard<std::mutex> lock(st.mutex);
        st.on_sleep = std::move(on_sleep);
        st.on_wake = std::move(on_wake);
        st.on_app_activity = std::move(on_app_activity);

        NSNotificationCenter* nc = [[NSWorkspace sharedWorkspace] notificationCenter];
        if (!nc) return;

        id sleep_tok = [nc addObserverForName:NSWorkspaceWillSleepNotification
                                       object:nil
                                        queue:[NSOperationQueue mainQueue]
                                   usingBlock:^(NSNotification*) {
                                       std::function<void()> cb;
                                       {
                                           std::lock_guard<std::mutex> g(observer_state().mutex);
                                           cb = observer_state().on_sleep;
                                       }
                                       if (cb) cb();
                                   }];
        id wake_tok = [nc addObserverForName:NSWorkspaceDidWakeNotification
                                      object:nil
                                       queue:[NSOperationQueue mainQueue]
                                  usingBlock:^(NSNotification*) {
                                      std::function<void()> cb;
                                      {
                                          std::lock_guard<std::mutex> g(observer_state().mutex);
                                          cb = observer_state().on_wake;
                                      }
                                      if (cb) cb();
                                  }];
        id launch_tok = [nc addObserverForName:NSWorkspaceDidLaunchApplicationNotification
                                        object:nil
                                         queue:[NSOperationQueue mainQueue]
                                    usingBlock:^(NSNotification*) {
                                        std::function<void()> cb;
                                        {
                                            std::lock_guard<std::mutex> g(observer_state().mutex);
                                            cb = observer_state().on_app_activity;
                                        }
                                        if (cb) cb();
                                    }];
        id term_tok = [nc addObserverForName:NSWorkspaceDidTerminateApplicationNotification
                                      object:nil
                                       queue:[NSOperationQueue mainQueue]
                                  usingBlock:^(NSNotification*) {
                                      std::function<void()> cb;
                                      {
                                          std::lock_guard<std::mutex> g(observer_state().mutex);
                                          cb = observer_state().on_app_activity;
                                      }
                                      if (cb) cb();
                                  }];

        if (sleep_tok) st.tokens.push_back(sleep_tok);
        if (wake_tok) st.tokens.push_back(wake_tok);
        if (launch_tok) st.tokens.push_back(launch_tok);
        if (term_tok) st.tokens.push_back(term_tok);
    }
}

void macos_unregister_system_observers() {
    @autoreleasepool {
        auto& st = observer_state();
        std::lock_guard<std::mutex> lock(st.mutex);
        NSNotificationCenter* nc = [[NSWorkspace sharedWorkspace] notificationCenter];
        if (nc) {
            for (id tok : st.tokens) {
                [nc removeObserver:tok];
            }
        }
        st.tokens.clear();
        st.on_sleep = nullptr;
        st.on_wake = nullptr;
        st.on_app_activity = nullptr;
    }
}

MacOSPermissionsInfo macos_permissions_diagnostics() {
    MacOSPermissionsInfo info;
    @autoreleasepool {
        // Non-prompting check (never shows an unsolicited macOS popup).
        info.accessibility_trusted = AXIsProcessTrusted() ? true : false;
        if (@available(macOS 10.15, *)) {
            info.screen_recording_granted = CGPreflightScreenCaptureAccess() ? true : false;
        } else {
            info.screen_recording_granted = true;
        }
        info.sm_app_service_available = sm_app_service_supported_and_bundled();
        info.running_from_app_bundle = !macos_app_bundle_path().empty();

        NSOperatingSystemVersion ver = [[NSProcessInfo processInfo] operatingSystemVersion];
        info.macos_version = std::to_string(ver.majorVersion) + "." +
                             std::to_string(ver.minorVersion) + "." +
                             std::to_string(ver.patchVersion);
#if defined(__arm64__) || defined(__aarch64__)
        info.architecture = "arm64";
#elif defined(__x86_64__)
        info.architecture = "x86_64";
#else
        info.architecture = "unknown";
#endif
    }
    return info;
}

bool macos_open_privacy_settings(const std::string& section) {
    @autoreleasepool {
        NSString* url_str = @"x-apple.systempreferences:com.apple.preference.security?Privacy";
        if (section == "accessibility") {
            url_str = @"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility";
        } else if (section == "automation") {
            url_str = @"x-apple.systempreferences:com.apple.preference.security?Privacy_Automation";
        } else if (section == "screen_recording") {
            url_str = @"x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture";
        }
        NSURL* url = [NSURL URLWithString:url_str];
        if (!url) return false;
        return [[NSWorkspace sharedWorkspace] openURL:url] ? true : false;
    }
}

} // namespace aigirl

#endif // __APPLE__
