// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <string>

namespace aigirl {

struct AppOptions {
    bool is_client_cmd{false};
    std::string client_cmd;
    std::string cmd_arg;
    std::string bind_window;
    std::string bind_env;
    std::string bind_workspace;
    bool has_bind_flag{false};

    float scale{1.0f};
    bool scale_override{false};
    bool toggle_panel{false};
    bool has_layer_flag{false};
    bool layer_overlay{true};
    bool watch_env{false};
    bool open_welcome{false};
    bool no_welcome{false};
    bool just_updated{false};
    int log_mode{0}; // 0=auto (TTY), 1=forced on, -1=forced off
};

class AIGirlApp {
public:
    AIGirlApp(int argc, char** argv);

    int run();

private:
    AppOptions opts_;
    bool show_help_{false};
    bool show_version_{false};
    bool parse_error_{false};

    void parse_args(int argc, char** argv);
    void print_help();
    int run_client();
    int run_daemon();
};

} // namespace aigirl
