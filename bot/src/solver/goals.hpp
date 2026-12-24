#pragma once

#include "state.hpp"

// What a run must collect and pass on the way: coins, portals, item counters.
namespace solver::detail {
    // Also builds the item graph of what has to be done before the coins can be taken.
    void findCoins(GJBaseGameLayer* layer);
    void checkCoins(PlayLayer* layer);
    int collectedCoins();
    bool hasAllCoins();
    bool sameCoins(std::vector<GameObject*> const& coins);
    // How much the item counters are filled towards what the coins need.
    int itemScore(GJBaseGameLayer* layer);
    int heading(PlayerObject* player);
    // Adds to a cell key what the coins depend on and itemsHash does not cover.
    void mixGoals(uint64_t& key, GJBaseGameLayer* layer);
    // How much likelier a cell is picked for lying on the way to its next missing coin or pickup.
    double coinPull(Cell const& cell);
    // Settles for the most coins reached so far. Returns false if there is nothing to give up.
    bool relaxGoals();

    void findBounds(PlayLayer* layer);
    // Whether the player has left everything around it far above or below. Such runs fly on through nothing for
    // long and would count as the furthest ones.
    bool outsideLevel(PlayLayer* layer);

    // Notes in a way what the search has given up on, and gives up on the same again before the way is replayed.
    void noteConcessions(saved_way::Way& way);
    void restoreConcessions(saved_way::Way const& way);

    void findGates(PlayLayer* layer);
    void checkGates(PlayLayer* layer);

    uint64_t itemsHash(GJBaseGameLayer* layer);
}
