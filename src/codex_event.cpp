// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "codex_event.hpp"
#include "platform.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <regex>
#include <vector>

namespace aigirl {
namespace {

using nlohmann::json;
const json empty_json;

const json& field(const json& object, std::string_view key) {
    if (const auto it = object.find(key); it != object.end()) return *it;
    return empty_json;
}

double timestamp(const json& record) {
    return parse_iso_timestamp(json_string(record, "timestamp"));
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::string message_text(const nlohmann::json& content) {
    if (content.is_string()) return content.get<std::string>();
    std::string text;
    if (content.is_array()) {
        for (const auto& part : content) {
            if (part.is_object() && part.contains("text") && part["text"].is_string()) {
                if (!text.empty()) text += "\n";
                text += part["text"].get<std::string>();
            }
        }
    }
    return text;
}

std::string to_lower_utf8(const std::string& str) {
    std::string result;
    result.reserve(str.size());
    for (size_t i = 0; i < str.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(str[i]);
        if (c >= 'A' && c <= 'Z') {
            result += static_cast<char>(c + 32);
        } else if (c == 0xD0 && i + 1 < str.size()) {
            unsigned char c2 = static_cast<unsigned char>(str[i + 1]);
            if (c2 >= 0x90 && c2 <= 0x9F) {
                result += static_cast<char>(0xD0);
                result += static_cast<char>(c2 + 0x20);
                ++i;
            } else if (c2 >= 0xA0 && c2 <= 0xAF) {
                result += static_cast<char>(0xD1);
                result += static_cast<char>(c2 - 0x20);
                ++i;
            } else if (c2 == 0x81) {
                result += static_cast<char>(0xD1);
                result += static_cast<char>(0x91);
                ++i;
            } else {
                result += static_cast<char>(c);
            }
        } else {
            result += static_cast<char>(c);
        }
    }
    return result;
}

std::string extract_user_prompt(const std::string& raw) {
    if (raw.empty()) return "";
    const std::string tag_open = "<USER_REQUEST>";
    const std::string tag_close = "</USER_REQUEST>";
    auto pos_open = raw.find(tag_open);
    if (pos_open != std::string::npos) {
        auto pos_close = raw.find(tag_close, pos_open + tag_open.size());
        if (pos_close != std::string::npos) {
            std::string content = raw.substr(pos_open + tag_open.size(), pos_close - (pos_open + tag_open.size()));
            size_t start = content.find_first_not_of(" \t\n\r");
            size_t end = content.find_last_not_of(" \t\n\r");
            if (start != std::string::npos && end != std::string::npos) {
                return content.substr(start, end - start + 1);
            }
            return content;
        }
    }
    return raw;
}

bool is_thanks_message(const std::string& text) {
    if (text.empty()) return false;
    std::string l = to_lower_utf8(text);
    static const std::vector<std::string> thanks_keywords = {
        "спасибо", "пасиб", "пасибо", "сяп", "благодар", "от души",
        "thank you", "thanks", "thx", "tysm", "дякую"
    };
    for (const auto& kw : thanks_keywords) {
        if (l.find(kw) != std::string::npos) return true;
    }
    return false;
}

PetState classify_tool_impl(const std::string& raw_name, const std::string& input, int depth) {
    auto name = lower(raw_name);
    if (name.find("request_user_input") != std::string::npos ||
        name.find("request_permissions") != std::string::npos ||
        name.find("elicitation") != std::string::npos) return PetState::NOTIFY;
    if (name.find("apply_patch") != std::string::npos || name.find("write_file") != std::string::npos ||
        name.find("edit_file") != std::string::npos || name.find("replace") != std::string::npos ||
        name.find("create_file") != std::string::npos || name.find("delete_file") != std::string::npos)
        return PetState::WORKING;

    if (name == "exec" || name == "functions.exec") {
        if (depth >= 2) return PetState::WORKING;
        static const std::regex nested(R"(tools\.([a-zA-Z0-9_]+)\s*\()");
        PetState result = PetState::THINKING;
        bool found = false;
        for (auto it = std::sregex_iterator(input.begin(), input.end(), nested);
             it != std::sregex_iterator(); ++it) {
            found = true;
            auto nested_name = (*it)[1].str();
            const auto lowered_nested = lower(nested_name);
            auto tool_state = (lowered_nested == "exec" || lowered_nested == "functions.exec")
                ? PetState::WORKING
                : classify_tool_impl(nested_name, input, depth + 1);
            if (tool_state == PetState::NOTIFY) tool_state = PetState::WORKING;
            if (tool_state == PetState::WORKING || result == PetState::THINKING) result = tool_state;
        }
        return found ? result : PetState::THINKING;
    }
    if (name == "exec_command" || name == "shell" || name == "shell_command" ||
        name == "functions.exec_command" || name == "command_execution") {
        std::string commands = input;
        auto args = nlohmann::json::parse(input, nullptr, false);
        if (args.is_object()) {
            auto cmd = args.contains("cmd") ? args["cmd"] : args.value("command", nlohmann::json());
            commands = cmd.is_string() ? cmd.get<std::string>() : cmd.dump();
        } else {
            static const std::regex cmd_re(R"re(\b(?:cmd|command)\s*:\s*("(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'))re");
            std::string extracted;
            for (auto it = std::sregex_iterator(input.begin(), input.end(), cmd_re);
                 it != std::sregex_iterator(); ++it) {
                auto quoted = (*it)[1].str();
                auto decoded = nlohmann::json::parse(quoted, nullptr, false);
                extracted += (decoded.is_string() ? decoded.get<std::string>() : quoted.substr(1, quoted.size() - 2)) + "\n";
            }
            if (!extracted.empty()) commands = extracted;
        }
        static const std::regex mutation(R"((\b(git\s+(commit|push|checkout|reset)|rm|mv|cp|mkdir|touch|tee|ninja|cmake|make|npm|pytest)\b|(^|[\s;|])[0-9]*>{1,2}|sed\s+(-i|--in-place)|\b(write_text|write_bytes|writelines|writeFile|appendFile|unlink|rename|replace|truncate)\s*\(|\.write\s*\(|\bopen\s*\([^\n]*,[\s]*["'][wax]|\b(INSERT\s+INTO|UPDATE\s+\w+\s+SET|DELETE\s+FROM|CREATE\s+TABLE|DROP\s+TABLE)\b))");
        static const std::regex read(R"(\b(rg|grep|cat|head|tail|ls|find|pwd|stat|wc|sed|git\s+(status|diff|log|show))\b|\b(read_text|read_bytes|readlines|readFile|readFileSync|load|loads)\s*\(|\.(read|readline)\s*\(|\bopen\s*\(|\bSELECT\b)");
        return !std::regex_search(commands, mutation) && std::regex_search(commands, read)
            ? PetState::READING : PetState::WORKING;
    }
    if (name.find("read_file") != std::string::npos || name.starts_with("read_") || name.find("__read") != std::string::npos ||
        name.find("search") != std::string::npos || name.find("browse") != std::string::npos ||
        name.find("list") != std::string::npos || name.find("fetch") != std::string::npos ||
        name.find("web") != std::string::npos || name.find("view_image") != std::string::npos) return PetState::READING;
    return PetState::WORKING;
}

PetState classify_tool(const std::string& raw_name, const std::string& input) {
    return classify_tool_impl(raw_name, input, 0);
}

bool user_content(const json& payload) {
    const auto& kinds = field(field(payload, "internal_chat_message_metadata_passthrough"),
                              "content_item_kinds");
    if (kinds.is_array()) return std::find(kinds.begin(), kinds.end(), "user.text") != kinds.end();
    return true;
}

bool thanks(std::string message) {
    if (message.starts_with("<environment_context>") || message.starts_with("# AGENTS.md")) return false;
    return is_thanks_message(extract_user_prompt(message));
}

bool input_item(const json& item) {
    return json_string(item, "type") == "userMessage" || json_string(item, "type") == "UserMessage";
}

bool tool_item(std::string_view type) {
    return type == "commandExecution" || type == "fileChange" || type == "mcpToolCall" ||
           type == "dynamicToolCall" || type == "collabAgentToolCall" ||
           type == "webSearch" || type == "imageView" || type == "imageGeneration";
}

} // namespace

std::string json_string(const nlohmann::json& object, std::string_view key) {
    const auto& value = field(object, key);
    return value.is_string() ? value.get<std::string>() : std::string{};
}

double parse_iso_timestamp(std::string_view ts) {
    if (ts.size() < 19) return 0;
    auto parse_digits = [&](size_t pos, size_t len, int& out) -> bool {
        if (pos + len > ts.size()) return false;
        int v = 0;
        for (size_t i = 0; i < len; ++i) {
            const unsigned char c = static_cast<unsigned char>(ts[pos + i]);
            if (c < '0' || c > '9') return false;
            v = v * 10 + (c - '0');
        }
        out = v;
        return true;
    };
    if (ts[4] != '-' || ts[7] != '-' || (ts[10] != 'T' && ts[10] != 't' && ts[10] != ' ') ||
        ts[13] != ':' || ts[16] != ':') {
        return 0;
    }
    int year = 0, mon = 0, day = 0, hour = 0, min = 0, sec = 0;
    if (!parse_digits(0, 4, year) || !parse_digits(5, 2, mon) || !parse_digits(8, 2, day) ||
        !parse_digits(11, 2, hour) || !parse_digits(14, 2, min) || !parse_digits(17, 2, sec)) {
        return 0;
    }
    if (year < 1970 || mon < 1 || mon > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || min < 0 || min > 59 || sec < 0 || sec > 60) {
        return 0;
    }
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = mon - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = min;
    tm.tm_sec = sec;
    const time_t base = utc_timegm(&tm);
    if (base <= 0) return 0;
    size_t pos = 19;
    double frac = 0.0;
    if (pos < ts.size() && (ts[pos] == '.' || ts[pos] == ',')) {
        ++pos;
        double place = 0.1;
        while (pos < ts.size() && std::isdigit(static_cast<unsigned char>(ts[pos]))) {
            frac += (ts[pos] - '0') * place;
            place *= 0.1;
            ++pos;
        }
    }
    int tz_offset_sec = 0;
    if (pos < ts.size() && (ts[pos] == '+' || ts[pos] == '-')) {
        const int sign = ts[pos] == '+' ? 1 : -1;
        ++pos;
        int tz_h = 0, tz_m = 0;
        if (parse_digits(pos, 2, tz_h)) {
            pos += 2;
            if (pos < ts.size() && ts[pos] == ':') ++pos;
            if (pos + 2 <= ts.size()) parse_digits(pos, 2, tz_m);
            tz_offset_sec = sign * (tz_h * 3600 + tz_m * 60);
        }
    }
    return static_cast<double>(base - tz_offset_sec) + frac;
}

SessionSource codex_source(std::string originator, const nlohmann::json& source) {
    originator = lower(std::move(originator));
    const auto kind = source.is_string() ? lower(source.get<std::string>()) : std::string{};
    if (originator == "codex desktop" || originator == "codex-desktop" || originator == "chatgpt")
        return SessionSource::CODEX_DESKTOP;
    if (originator == "codex-tui" || originator == "codex_exec" || originator == "codex-exec" ||
        kind == "cli" || kind == "exec") return SessionSource::CODEX_CLI;
    if (kind == "vscode" || kind == "appserver" || kind == "app_server")
        return SessionSource::CODEX_IDE;
    return SessionSource::UNKNOWN;
}

bool codex_child(const nlohmann::json& source) {
    return (source.is_object() && source.contains("subagent")) ||
           (source.is_string() && lower(source.get<std::string>()) == "subagent");
}

bool codex_helper(std::string originator) {
    originator = lower(std::move(originator));
    return originator == "codexgirl" || originator == "aigirl";
}

RolloutEvent parse_codex_record(const nlohmann::json& record) {
    RolloutEvent output;
    const auto type = json_string(record, "type");
    const auto& payload = field(record, "payload");
    if (!payload.is_object()) return output;
    const auto kind = json_string(payload, "type");
    SessionEvent event;
    event.timestamp = timestamp(record);
    event.turn_id = json_string(payload, "turn_id");
    event.root_turn_id = json_string(payload, "root_turn_id");
    if (type == "session_meta") {
        SessionInfo info;
        info.id = json_string(payload, "id");
        info.cwd = json_string(payload, "cwd");
        const auto originator = json_string(payload, "originator");
        const auto& source = field(payload, "source");
        info.source = codex_source(originator, source);
        info.child = codex_child(source) || json_string(payload, "thread_source") == "subagent";
        info.helper = codex_helper(originator);
        output.metadata = std::move(info);
        event.kind = EventKind::METADATA;
        event.label = "session_meta";
    } else if (type == "turn_context") {
        event.kind = EventKind::CONTEXT;
        event.label = "turn_context";
        event.model = json_string(payload, "model");
        event.effort = json_string(payload, "effort");
        event.cwd = json_string(payload, "cwd");
    } else if (type == "event_msg") {
        if (kind == "thread_settings_applied") {
            event.kind = EventKind::SETTINGS;
            const auto& settings = field(payload, "thread_settings");
            event.model = json_string(settings, "model");
            event.effort = json_string(settings, "reasoning_effort");
            event.cwd = json_string(settings, "cwd");
        } else if (kind == "task_started") {
            event.kind = EventKind::START;
        } else if (kind == "task_complete") {
            event.kind = EventKind::COMPLETE;
        } else if (kind == "turn_aborted") {
            event.kind = EventKind::INTERRUPT;
        } else if (kind == "error" && field(payload, "codex_error_info") != "responseStreamDisconnected") {
            if (field(payload, "will_retry") == true) return output;
            event.kind = EventKind::FAIL;
        } else if (kind == "user_message") {
            const auto input = json_string(payload, "message");
            if (input.starts_with("<environment_context>") || input.starts_with("# AGENTS.md")) return output;
            event.kind = EventKind::INPUT;
            event.thanks = thanks(input);
        } else if (kind == "agent_reasoning" || kind == "agent_reasoning_raw_content") {
            event.kind = EventKind::THINK;
        } else if (kind == "item_completed") {
            const auto& item = field(payload, "item");
            const auto name = json_string(item, "type");
            if (name == "AgentMessage") {
                event.kind = EventKind::WORK;
            } else if (name == "Reasoning") {
                event.kind = EventKind::THINK;
            } else if (input_item(item)) {
                event.kind = EventKind::INPUT;
                event.thanks = thanks(message_text(field(item, "content")));
            } else {
                return output;
            }
        } else {
            if (kind == "token_count") {
                output.limits = parse_codex_limits(field(payload, "rate_limits"));
                output.limits_timestamp = event.timestamp;
            }
            return output;
        }
        event.label = kind;
    } else if (type == "response_item") {
        if (kind == "function_call" || kind == "custom_tool_call") {
            event.kind = EventKind::TOOL_START;
            event.call_id = json_string(payload, "call_id");
            if (event.call_id.empty()) event.call_id = json_string(payload, "id");
            const auto name = json_string(payload, "name");
            const auto& raw = field(payload, kind == "function_call" ? "arguments" : "input");
            // Tool descriptions and arguments are used only for the reading/working sprite.
            const auto args = raw.is_string() ? raw.get<std::string>() : raw.dump();
            event.tool_sprite = classify_tool(name, args.substr(0, 16384));
            const auto lname = lower(name);
            event.approval = (lname == "request_permissions" || lname == "functions.request_permissions");
        } else if (kind == "function_call_output" || kind == "custom_tool_call_output") {
            event.kind = EventKind::TOOL_END;
            event.call_id = json_string(payload, "call_id");
            if (event.call_id.empty()) event.call_id = json_string(payload, "id");
        } else if (kind == "reasoning") {
            event.kind = EventKind::THINK;
        } else if (kind == "message") {
            const auto role = json_string(payload, "role");
            if (role == "assistant") {
                event.kind = EventKind::WORK;
            } else if (role == "user" && user_content(payload)) {
                const auto input = message_text(field(payload, "content"));
                if (input.empty() || input.starts_with("<environment_context>") || input.starts_with("# AGENTS.md"))
                    return output;
                event.kind = EventKind::INPUT;
                event.thanks = thanks(input);
            } else {
                return output;
            }
        } else {
            return output;
        }
        event.label = kind;
    } else {
        return output;
    }
    output.event = std::move(event);
    return output;
}

std::optional<TaskState> parse_app_server_status(const nlohmann::json& status) {
    const auto type = json_string(status, "type");
    if (type == "idle") return TaskState::IDLE;
    if (type == "systemError") return TaskState::ERROR;
    if (type != "active") return std::nullopt;
    const auto& flags = field(status, "activeFlags");
    if (flags.is_array() && std::find(flags.begin(), flags.end(), "waitingOnApproval") != flags.end())
        return TaskState::WAITING_APPROVAL;
    return TaskState::WORKING;
}

std::optional<SessionEvent> parse_app_server_event(const nlohmann::json& message) {
    SessionEvent event;
    const auto method = json_string(message, "method");
    const auto& params = field(message, "params");
    event.label = method;
    event.timestamp = epoch_now();
    event.turn_id = json_string(params, "turnId");
    if (method == "turn/started" || method == "turn/completed") {
        const auto& turn = field(params, "turn");
        event.turn_id = json_string(turn, "id");
        if (event.turn_id.empty()) return std::nullopt;
        const auto status = json_string(turn, "status");
        if (method == "turn/started" && status == "inProgress") event.kind = EventKind::START;
        else if (method == "turn/completed" && status == "completed") event.kind = EventKind::COMPLETE;
        else if (method == "turn/completed" && status == "failed") event.kind = EventKind::FAIL;
        else if (method == "turn/completed" && status == "interrupted") event.kind = EventKind::INTERRUPT;
        else return std::nullopt;
    } else if (method == "item/started" || method == "item/completed") {
        const auto& item = field(params, "item");
        const auto type = json_string(item, "type");
        if (event.turn_id.empty()) return std::nullopt;
        if (tool_item(type)) {
            event.kind = method == "item/started" ? EventKind::TOOL_START : EventKind::TOOL_END;
            const auto id = json_string(item, "id");
            if (id.empty()) return std::nullopt;
            event.call_id = "server:" + id;
            event.tool_sprite = type == "webSearch" || type == "imageView" ? PetState::READING : PetState::WORKING;
        } else if (type == "reasoning") {
            event.kind = EventKind::THINK;
        } else if (type == "agentMessage") {
            event.kind = EventKind::WORK;
        } else {
            return std::nullopt;
        }
    } else {
        return std::nullopt;
    }
    return event;
}

nlohmann::json parse_codex_limits(const nlohmann::json& limits) {
    json parsed = json::object();
    const auto& id = field(limits, "limit_id");
    if (!id.is_null() && id != "codex") return parsed;
    for (const auto* key : {"primary", "secondary"}) {
        const auto& window = field(limits, key);
        const auto& used = field(window, "used_percent");
        const auto& minutes = field(window, "window_minutes");
        const auto& reset = field(window, "resets_at");
        if (!used.is_number() || !std::isfinite(used.get<double>())) continue;
        parsed[key] = {{"remaining_percent", std::clamp(100.0 - used.get<double>(), 0.0, 100.0)},
                       {"window_minutes", minutes.is_number() ? static_cast<int>(std::llround(minutes.get<double>())) : 0},
                       {"resets_at", reset.is_number() ? static_cast<long long>(std::llround(reset.get<double>())) : 0LL}};
    }
    return parsed;
}

} // namespace aigirl
