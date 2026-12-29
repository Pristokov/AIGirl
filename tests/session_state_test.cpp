#include "codex_event.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace aigirl;
using nlohmann::json;

namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

json record(std::string_view type, json payload) {
    return {{"timestamp", "2026-12-05T00:00:00.123Z"}, {"type", type}, {"payload", std::move(payload)}};
}

} // namespace

int main() {
    try {
        StateEngine engine;
        SessionInfo session;
        const auto apply = [&](std::string_view type, const json& payload, bool replay = false) {
            const auto result = parse_codex_record(record(type, payload));
            return result.event && engine.apply(session, *result.event, replay);
        };
        auto meta = parse_codex_record(record("session_meta",
            {{"id", "desktop"}, {"originator", "Codex Desktop"}, {"source", "vscode"}}));
        require(meta.metadata->source == SessionSource::CODEX_DESKTOP, "Desktop originator wins over vscode");
        require(codex_source("codex-tui", "vscode") == SessionSource::CODEX_CLI, "TUI originator wins over vscode");
        require(codex_source("", "vscode") == SessionSource::CODEX_IDE, "IDE source remains distinct");
        require(codex_source("", "unknown") == SessionSource::UNKNOWN, "unverified source remains unknown");
        require(codex_child({{"subagent", {{"thread_spawn", {{"depth", 1}}}}}}), "spawned agent detected");
        require(codex_helper("CodexGirl"), "legacy companion helper detected");

        require(engine.apply(session, *meta.event) && session.state == TaskState::IDLE, "session metadata to idle");
        require(std::abs(session.last_event_time - std::floor(session.last_event_time) - 0.123) < 0.00001,
                "time ordering retains subsecond precision");
        require(!apply("event_msg", {{"type", "task_started"}, {"turn_id", "child"}, {"root_turn_id", "a"}}),
                "child events cannot start a main turn");
        apply("event_msg", {{"type", "task_started"}, {"turn_id", "a"}, {"root_turn_id", "a"}});
        require(session.state == TaskState::THINKING, "task start to thinking");
        apply("turn_context", {{"turn_id", "a"}, {"model", "gpt-6.2-sol"}, {"effort", "high"}});
        apply("event_msg", {{"type", "thread_settings_applied"}, {"thread_settings", {{"model", "next"}}}});
        require(session.model == "gpt-6.2-sol" && session.effort == "high", "active turn context outranks settings");

        apply("response_item", {{"type", "function_call"}, {"call_id", "read"},
                              {"name", "exec_command"}, {"arguments", R"({"cmd":"rg pattern"})"}});
        require(session.state == TaskState::TOOL_CALL && session.sprite == PetState::READING, "reading tool");
        apply("response_item", {{"type", "custom_tool_call"}, {"call_id", "write"}, {"name", "apply_patch"}});
        require(session.state == TaskState::TOOL_CALL && session.sprite == PetState::WORKING, "parallel write tool");
        apply("event_msg", {{"type", "task_started"}, {"turn_id", "a"}});
        require(session.state == TaskState::TOOL_CALL, "duplicate start leaves pending calls intact");
        apply("turn_context", {{"turn_id", "a"}, {"model", "gpt-6.2-astra"}, {"effort", "xhigh"}});
        require(session.state == TaskState::TOOL_CALL && session.model == "gpt-6.2-astra" &&
                session.effort == "xhigh", "model change preserves tool execution");
        apply("response_item", {{"type", "function_call"}, {"call_id", "perm"}, {"name", "request_permissions"}});
        require(session.state == TaskState::WAITING_APPROVAL, "explicit permission request");
        apply("response_item", {{"type", "function_call_output"}, {"call_id", "perm"}});
        require(session.state == TaskState::TOOL_CALL && session.sprite == PetState::WORKING, "approval resolves independently");
        apply("response_item", {{"type", "custom_tool_call_output"}, {"call_id", "write"}});
        require(session.state == TaskState::TOOL_CALL && session.sprite == PetState::READING, "other tool survives");
        apply("response_item", {{"type", "function_call_output"}, {"call_id", "read"}});
        require(session.state == TaskState::THINKING, "all tools resolved");

        apply("response_item", {{"type", "message"}, {"role", "assistant"}, {"phase", "final_answer"}});
        require(session.state == TaskState::WORKING, "final message is not a terminal event");
        require(!apply("event_msg", {{"type", "task_complete"}, {"turn_id", "old"}}), "stale terminal event ignored");
        require(!apply("event_msg", {{"type", "error"}, {"will_retry", true}}), "retryable error stays active");
        require(!apply("event_msg", {{"type", "item_completed"},
            {"turn_id", "a"}, {"item", {{"type", "CommandExecution"}, {"status", "failed"}}}}), "tool failure is not turn failure");
        require(!apply("event_msg", {{"type", nullptr}, {"item", 7}}), "ill-typed record is safe");
        require(session.state == TaskState::WORKING, "unknown input leaves the last confirmed state");

        apply("event_msg", {{"type", "task_complete"}, {"turn_id", "a"}});
        require(session.state == TaskState::COMPLETED && session.completion_serial == 1, "live success confirmed");
        apply("event_msg", {{"type", "task_complete"}, {"turn_id", "a"}});
        require(session.completion_serial == 1, "terminal success only once");
        apply("event_msg", {{"type", "task_started"}, {"turn_id", "b"}});
        apply("event_msg", {{"type", "turn_aborted"}, {"turn_id", "b"}, {"reason", "interrupted"}});
        apply("event_msg", {{"type", "task_complete"}, {"turn_id", "b"}});
        require(session.state == TaskState::INTERRUPTED, "abort is distinct from success");
        apply("event_msg", {{"type", "task_started"}, {"turn_id", "c"}});
        apply("event_msg", {{"type", "error"}, {"turn_id", "c"}});
        require(session.state == TaskState::ERROR, "terminal error distinguished");
        apply("event_msg", {{"type", "task_started"}, {"turn_id", "d"}}, true);
        apply("event_msg", {{"type", "task_complete"}, {"turn_id", "d"}}, true);
        require(session.state == TaskState::COMPLETED && session.completion_serial == 1, "historical success makes no edge");

        const auto app_event = [](std::string_view method, const json& params) {
            return parse_app_server_event({{"method", method}, {"params", params}});
        };
        const auto start = app_event("turn/started",
            {{"threadId", "t"}, {"turn", {{"id", "e"}, {"status", "inProgress"}, {"items", json::array()}}}});
        require(start && engine.apply(session, *start) && session.state == TaskState::THINKING, "App Server turn start");
        const auto item = json{{"threadId", "t"}, {"turnId", "e"},
            {"item", {{"id", "cmd"}, {"type", "commandExecution"}, {"status", "inProgress"}}}};
        require(engine.apply(session, *app_event("item/started", item)) && session.state == TaskState::TOOL_CALL,
                "App Server item start");
        require(engine.apply(session, *app_event("item/completed", item)) && session.state == TaskState::THINKING,
                "App Server item completion");
        const auto failure = app_event("turn/completed",
            {{"threadId", "t"}, {"turn", {{"id", "e"}, {"status", "failed"}, {"error", {{"message", "private"}}}}}});
        require(failure && engine.apply(session, *failure) && session.state == TaskState::ERROR, "App Server failed status");
        require(session_diagnostics(session).dump().find("private") == std::string::npos, "raw error stays private");
        require(parse_app_server_status({{"type", "active"}, {"activeFlags", {"waitingOnApproval"}}}) ==
                    TaskState::WAITING_APPROVAL, "App Server approval flag");
        require(parse_app_server_status({{"type", "active"}, {"activeFlags", {"waitingOnUserInput"}}}) ==
                    TaskState::WORKING, "asking for user input does not imply an approval");
        require(!parse_app_server_status({{"type", "notLoaded"}}), "a different backend might own this turn");

        // Regression tests: mixed-case nested tools.Exec recursion, NOTIFY preservation, functions.request_permissions, id fallback on TOOL_END
        const auto nested_exec = parse_codex_record(record("response_item", {
            {"type", "custom_tool_call"}, {"call_id", "rec"}, {"name", "exec"}, {"input", "tools.Exec(foo)"}
        }));
        require(nested_exec.event && nested_exec.event->tool_sprite == PetState::WORKING,
                "mixed-case tools.Exec must not recurse infinitely");
        apply("event_msg", {{"type", "task_started"}, {"turn_id", "reg"}});
        apply("response_item", {{"type", "function_call"}, {"id", "id-only"}, {"name", "request_user_input"}});
        require(session.state == TaskState::TOOL_CALL && session.sprite == PetState::NOTIFY,
                "request_user_input must keep NOTIFY sprite");
        apply("response_item", {{"type", "function_call_output"}, {"id", "id-only"}});
        require(session.state == TaskState::THINKING, "TOOL_END must fall back to id when call_id is absent");
        apply("response_item", {{"type", "function_call"}, {"call_id", "fp"}, {"name", "functions.request_permissions"}});
        require(session.state == TaskState::WAITING_APPROVAL && session.sprite == PetState::NOTIFY,
                "functions.request_permissions must trigger WAITING_APPROVAL");
        apply("response_item", {{"type", "function_call_output"}, {"call_id", "fp"}});
        require(session.state == TaskState::THINKING, "functions.request_permissions resolves cleanly");

        std::cout << "Parser and state engine checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
