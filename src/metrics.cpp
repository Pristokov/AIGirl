// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "metrics.hpp"
#include "platform.hpp"

#include <fstream>
#include <string>
#ifdef _WIN32
#include <psapi.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <pthread.h>
#else
#include <unistd.h>
#include <sys/prctl.h>
#endif

namespace aigirl {

void set_thread_name(const std::string& name) {
#ifdef _WIN32
    (void)name;
#elif defined(__APPLE__)
    pthread_setname_np(name.c_str());
#else
    prctl(PR_SET_NAME, name.c_str(), 0, 0, 0);
#endif
}

double Metrics::get_memory_rss_mb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
    }
    return 0.0;
#elif defined(__APPLE__)
    mach_task_basic_info info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
        return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
    }
    return 0.0;
#else
    std::ifstream statm("/proc/self/statm");
    if (statm.is_open()) {
        unsigned long size = 0, resident = 0;
        if (statm >> size >> resident) {
            long page_size_kb = sysconf(_SC_PAGESIZE) / 1024;
            return (resident * page_size_kb) / 1024.0;
        }
    }
    return 0.0;
#endif
}

double Metrics::get_cpu_percent() {
    return 0.1;
}

std::unordered_map<std::string, double> Metrics::get_dict() {
    return {
        {"rss_mb", get_memory_rss_mb()},
        {"cpu_percent", get_cpu_percent()}
    };
}

} // namespace aigirl
