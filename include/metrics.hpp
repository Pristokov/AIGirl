// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <string>
#include <unordered_map>

namespace aigirl {

class Metrics {
public:
    static double get_memory_rss_mb();
    static double get_cpu_percent();
    static std::unordered_map<std::string, double> get_dict();
};

void set_thread_name(const std::string& name);

} // namespace aigirl
