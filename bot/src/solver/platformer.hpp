#pragma once

#include "state.hpp"

// The search in platformer levels: the player walks both ways and nothing scrolls by itself.
namespace solver::detail {
    // Forgets the previous level and looks for the finish and the level checkpoints.
    void startPlatformer(PlayLayer* layer);
    // Runs between physics steps. Returns false if it abandoned the exploration instead.
    bool platformerBoundary(PlayLayer* layer);
    // Picks up coins and level checkpoints the player touches.
    void platformerTouch(PlayLayer* layer);
    // Notes what ended a run short of the finish.
    void platformerRunEnded(PlayLayer* layer);
    void platformerRestart(PlayLayer* layer);
    // The search got to the finish: the run from the start that checks the path comes next.
    void platformerFinished(PlayLayer* layer);
    // Runs between physics steps of that check.
    void platformerVerifyBoundary(PlayLayer* layer);
    // How much of the way from the start to the finish the best run has covered.
    int platformerPercent();
    // respawnAt that also works in platformers.
    void returnTo(PlayLayer* layer, Cell const& cell);
}
