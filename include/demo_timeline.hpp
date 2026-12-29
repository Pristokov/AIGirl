// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once
#include <functional>
#include <vector>
#include <utility>

namespace aigirl {
class DemoTimeline {
public:
    struct Step { double duration; std::function<void()> action; };
    void start(std::vector<Step> steps, double now) {
        cancel();
        steps_ = std::move(steps);
        next_ = now;
    }
    void cancel() { steps_.clear(); index_ = 0; }
    void update(double now) {
        if (steps_.empty() || now < next_) return;
        if (index_ == steps_.size()) { cancel(); return; }
        const auto step = steps_[index_++];
        next_ = now + step.duration;
        step.action();
    }
    bool running() const { return !steps_.empty(); }
private:
    std::vector<Step> steps_;
    size_t index_{0};
    double next_{0};
};
} // namespace aigirl
