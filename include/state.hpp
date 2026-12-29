// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace aigirl {

enum class PetState {
    IDLE,
    WALK,
    DRAG,
    FALL,
    BOUNCE,
    PETTED,
    THINKING,
    READING,
    WORKING,
    NOTIFY,
    TASK_COMPLETE
};

inline std::string state_to_string(PetState s) {
    switch (s) {
        case PetState::IDLE: return "idle";
        case PetState::WALK: return "walk";
        case PetState::DRAG: return "drag";
        case PetState::FALL: return "fall";
        case PetState::BOUNCE: return "bounce";
        case PetState::PETTED: return "petted";
        case PetState::THINKING: return "thinking";
        case PetState::READING: return "reading";
        case PetState::WORKING: return "working";
        case PetState::NOTIFY: return "notify";
        case PetState::TASK_COMPLETE: return "task_complete";
    }
    return "idle";
}

inline std::string sprite_state_key(PetState state, int walk_direction) {
    if (state == PetState::WALK) return walk_direction < 0 ? "walk_left" : "walk_right";
    return state_to_string(state);
}

inline PetState string_to_state(std::string_view s) {
    if (s == "walk") return PetState::WALK;
    if (s == "drag") return PetState::DRAG;
    if (s == "fall") return PetState::FALL;
    if (s == "bounce") return PetState::BOUNCE;
    if (s == "petted") return PetState::PETTED;
    if (s == "thinking") return PetState::THINKING;
    if (s == "reading") return PetState::READING;
    if (s == "working") return PetState::WORKING;
    if (s == "notify") return PetState::NOTIFY;
    if (s == "task_complete") return PetState::TASK_COMPLETE;
    return PetState::IDLE;
}

std::string get_quote(const std::string& char_key, const std::string& category);

} // namespace aigirl
