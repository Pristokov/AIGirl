// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <string>
#include <vector>

#include <QWidget>

#include "palette.hpp"

namespace aigirl {

struct ReleaseSummary {
    std::string version;
    std::vector<std::string> items;
};

ReleaseSummary release_summary_for(const std::string& version);

std::vector<ReleaseSummary> release_summaries_since(const std::string& previous_version,
                                                    const std::string& current_version);

QWidget* create_whats_new_popup(const std::string& version,
                                const Palette& palette,
                                QWidget* center_on = nullptr,
                                const std::string& previous_version = {});

} // namespace aigirl
