#pragma once

#include "state.hpp"

// The search in levels that scroll by themselves.
namespace solver::detail {
    // Respawns at a promising cell.
    void restart(PlayLayer* layer);
    // Runs between physics steps. Returns false if it abandoned the exploration instead.
    bool atBoundary(PlayLayer* layer);
}
