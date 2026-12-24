#pragma once

#include "state.hpp"

// Putting the player back into a cell or to the level start, and the buttons held there.
namespace solver::detail {
    // Presses and releases the buttons that differ from the ones held now.
    void setHeld(GJBaseGameLayer* layer, buttons::Mask held);
    void restartFromStart(PlayLayer* layer);
    void respawnAt(PlayLayer* layer, Cell const& cell);
    // The checkpoints of the cells are only set aside: freeing gigabytes at once stops the game for half a minute.
    void releaseCells();
    // Frees what was set aside, until the time is up.
    void freeCheckpoints(Clock::duration time);
}
