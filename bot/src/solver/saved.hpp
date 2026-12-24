#pragma once

#include "../core/saved_way.hpp"
#include "state.hpp"

// The best way of a search, kept in a file per level for the next search of it. Classic levels only.
namespace solver::detail {
    // The way saved for this level that a search with these options can start from, or nullptr.
    saved_way::Way const* savedWay(PlayLayer* layer, bool coins, bool portals);
    // The saved way died early when replayed: it is set aside, so that nothing promises it any more.
    void dropSavedWay(PlayLayer* layer);
    // Saves the best way of the search, unless the file holds a better one.
    void saveWay(PlayLayer* layer);
    // The level is beaten.
    void deleteSavedWays(PlayLayer* layer);
    // Drops what was read for the previous level.
    void forgetLevel();
    // Takes the fingerprint of the level, once all its objects are there. Ways can be read only after that.
    void readLevel(PlayLayer* layer);
}
