#pragma once

#include "state.hpp"

// Removes needless inputs from the found path and checks the result from the level start.
namespace solver::detail {
    void startPolish(PlayLayer* layer);
    // Runs between physics steps while polishing. Returns false if it ended the trial instead.
    bool polishBoundary(PlayLayer* layer);
    void rejectTrial(PlayLayer* layer);
    // The trial matches the found path again from `until` on, so anchors in between no longer hold.
    void acceptTrial(PlayLayer* layer, unsigned until);
    // The polished run failed at `frame`: puts back the last removal before it. False if there is none left.
    bool repair(unsigned frame);
    // Replays `inputs` from the latest valid anchor at or before `frame`.
    void replayFrom(PlayLayer* layer, std::vector<macro::Input> inputs, unsigned frame);
}
