#pragma once

#include "../core/buttons.hpp"
#include "../core/item_graph.hpp"
#include "../macro.hpp"
#include "../practice_fix.hpp"
#include "../solver.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

// Shared by the solver modules only; the rest of the mod uses solver.hpp.
namespace solver::detail {
    using Clock = std::chrono::steady_clock;

    // Held buttons may change every DECISION units of m_currentProgress (two physics ticks).
    inline constexpr unsigned DECISION = 4;
    inline constexpr int KINDS = 1 << 10;
    inline constexpr int MAX_COINS = 3;

    // Portals that overlap in x are alternative routes: touching any one of them passes the gate.
    struct Gate {
        float right;
        std::vector<GameObject*> portals;
        int misses = 0;
        bool proven = false;
        bool dropped = false;
    };

    // How low and high the objects reach in one stretch of the level that a player can touch.
    struct Column {
        float low = 1e9f;
        float high = -1e9f;
    };

    // A reached state and the inputs from its parent (or the level start) up to it.
    struct Node {
        int parent;
        size_t decision;
        unsigned frame;
        uint64_t cell;
        std::vector<macro::Input> inputs;
    };

    struct Cell {
        int node;
        CheckpointObject* checkpoint;
        uint64_t rng;
        practice_fix::Snapshot player1;
        practice_fix::Snapshot player2;
        std::vector<GameObject*> coins;
        int kind;
        buttons::Mask held;
        size_t nextGate;
        cocos2d::CCPoint position;
        int visits = 0;
        // Item counters filled towards what the coins need.
        int items = 0;
        // Way the first player was going: 1 right, -1 left, 0 up or down in rotated gameplay.
        int heading = 1;

        int coinCount() const {
            return std::min(static_cast<int>(coins.size()), MAX_COINS);
        }
    };

    enum class Phase { Search, Polish, Verify };

    // A checkpoint on the found path. It stops being valid once a removed input changes the path before it.
    struct Anchor {
        unsigned frame;
        Cell const* cell;
        bool valid = true;
    };

    struct State {
        bool active = false;
        Phase phase = Phase::Search;
        Options options;
        bool coins = false;
        int requiredCoins = 0;
        std::vector<GameObject*> coinObjects;
        // What opens the coins: the graph, the object of each of its sources, and the total the counters need.
        item_graph::Graph graph;
        std::vector<GameObject*> sourceObjects;
        int requiredItems = 0;
        int bestItems = 0;
        // The level reverses or rotates gameplay, so passing a coin does not mean it is gone for good.
        bool turns = false;
        // Runs ended for having lost each coin, or -1 once some run collected it.
        std::vector<int> coinMisses;
        bool portals = false;
        std::vector<Gate> gates;
        std::vector<Column> columns;
        std::vector<Node> nodes;
        std::unordered_map<uint64_t, Cell> cells;
        // The objects a respawn has to reset; built on the first one.
        geode::Ref<cocos2d::CCArray> changingObjects;
        // Furthest decision reached with each number of coins, and the attempt that last moved one.
        std::array<size_t, MAX_COINS + 1> furthest{};
        int advancedAt = 0;
        // Furthest decision at the last forgetOldCells.
        size_t forgottenAt = 0;
        // Furthest decision per kind of player state and number of coins.
        std::vector<size_t> kindFurthest = std::vector<size_t>(KINDS * (MAX_COINS + 1));
        // The running exploration: started at node `parent` (-1 is the level start) at decision `base`.
        int parent = -1;
        size_t base = 0;
        // Recorded the way bot::record does, so the playback presses on exactly the same frames.
        std::vector<macro::Input> inputs;
        // Coins picked up on the way here. Counted by the solver itself: GD keeps secret coins
        // out of m_collectedItems.
        std::vector<GameObject*> pickedCoins;
        size_t nextGate = 0;
        double pressChance = 0;
        double releaseChance = 0;
        size_t idle = 0;
        buttons::Mask want = 0;
        buttons::Mask held = 0;
        size_t lastDecision = SIZE_MAX;
        // Polish and verify: `found` is the search result, `polished` the accepted inputs so far, `replay`
        // the inputs injected now. Polish tests removing polished[pair] and
        // polished[partner], the next input of the same button.
        std::vector<macro::Input> found;
        std::vector<macro::Input> polished;
        std::vector<macro::Input> replay;
        std::vector<Anchor> anchors;
        // Accepted removals, in order. The verify run puts back repairBatch of them after failing at failedAt.
        std::vector<std::array<macro::Input, 2>> removed;
        size_t repairBatch = 0;
        unsigned failedAt = 0;
        size_t pair = 0;
        size_t partner = 0;
        size_t next = 0;
        size_t nextAnchor = 0;
        Clock::time_point polishDeadline;
        double searchSeconds = 0;
        bool injecting = false;
        bool died = false;
        // What ended the run, and the causes near the front since the search got stuck.
        std::string cause;
        std::map<std::string, int> stuckCauses;
        int stuckReported = 0;
        bool finished = false;
        int attempts = 0;
        int best = 0;
        uint64_t ticks = 0;
        std::mt19937_64 random{1};
        float musicVolume = 0;
        float sfxVolume = 0;
        Clock::time_point started;
        // Seconds spent under the current time limit. Time the game stood still does not count.
        double limitUsed = 0;
    };

    extern State s;

    inline double secondsSince(Clock::time_point start) {
        return std::chrono::duration<double>(Clock::now() - start).count();
    }

    inline size_t decisionAt(GJBaseGameLayer* layer) {
        return layer->m_gameState.m_currentProgress / DECISION;
    }

    inline void mix(uint64_t& hash, int64_t value) {
        hash = (hash ^ static_cast<uint64_t>(value)) * 0x9e3779b97f4a7c15;
        hash ^= hash >> 29;
    }
}
