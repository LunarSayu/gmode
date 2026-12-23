#pragma once

#include "state.hpp"

// What a run must collect and pass on the way: coins, portals, item counters.
namespace solver::detail {
    void findCoins(GJBaseGameLayer* layer);
    void checkCoins(PlayLayer* layer);
    int collectedCoins();
    bool hasAllCoins();
    bool sameCoins(std::vector<GameObject*> const& coins);
    // How much likelier a cell is picked for lying on the way to its next missing coin.
    double coinPull(Cell const& cell);
    // Settles for the most coins reached so far. Returns false if there is nothing to give up.
    bool relaxGoals();

    void findGates(PlayLayer* layer);
    void checkGates(PlayLayer* layer);

    uint64_t itemsHash(GJBaseGameLayer* layer);
}
