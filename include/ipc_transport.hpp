// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once
#include <nlohmann/json.hpp>

namespace aigirl {
void set_ipc_timeout(int fd);
nlohmann::json receive_ipc_json(int fd);
bool write_ipc_json(int fd, const nlohmann::json& value);
} // namespace aigirl
