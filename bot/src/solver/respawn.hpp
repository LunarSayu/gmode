#pragma once

#include "state.hpp"

// Putting the player back into a cell or to the level start, and the buttons held there.
namespace solver::detail {
    // Presses and releases the buttons that differ from the ones held now.
    void setHeld(GJBaseGameLayer* layer, buttons::Mask held);
    void restartFromStart(PlayLayer* layer);
    void respawnAt(PlayLayer* layer, Cell const& cell);
    void releaseCells();
}
