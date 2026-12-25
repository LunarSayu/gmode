#pragma once

#include "../core/bands.hpp"
#include "../core/buttons.hpp"
#include "../core/classic_search.hpp"
#include "../core/item_graph.hpp"
#include "../core/saved_way.hpp"
#include "../macro.hpp"
#include "../practice_fix.hpp"
#include "../solver.hpp"
#include "lean_level.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

// Shared by the solver modules only; the rest of the mod uses solver.hpp.
namespace solver::detail {
    using Clock = std::chrono::steady_clock;
    using classic::DECISION;
    using classic::mix;
    using classic::Node;

    inline constexpr int KINDS = 1 << 10;
    inline constexpr int MAX_COINS = 3;

    // Portals that overlap in x are alternative routes: touching any one of them passes the gate.
    struct Gate {
        float right;
        std::vector<GameObject*> portals;
        int misses = 0;
        bool reached = false;
        bool proven = false;
        bool dropped = false;
    };

    // What stood around one stretch of the level when a player was there.
    struct Surroundings {
        int seenAt = 0;
        std::vector<bands::Band> bands;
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
        // Told apart from its neighbours only because the front stood still.
        bool fine = false;

        int coinCount() const {
            return std::min(static_cast<int>(coins.size()), MAX_COINS);
        }
    };

    // Check replays the polished path from the start the fast way of the search and repairs it. Verify is the last
    // replay, under the conditions of the playback.
    enum class Phase { Search, Polish, Check, Verify };

    // A checkpoint on the found path. It stops being valid once a removed input changes the path before it.
    struct Anchor {
        unsigned frame;
        Cell const* cell;
        bool valid = true;
    };

    struct State {
        bool active = false;
        // The level searched. A stopped search keeps everything and can go on while the player stays in it.
        PlayLayer* level = nullptr;
        Clock::time_point stoppedAt;
        // Stopped halfway through replaying the saved way.
        bool stoppedReplaying = false;
        Clock::time_point savedAt;
        // Where the run that saved the way being replayed was, and how many of these have been passed.
        std::vector<saved_way::Mark> marks;
        size_t nextMark = 0;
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
        std::unordered_map<int, Surroundings> surroundings;
        std::vector<Node> nodes;
        std::unordered_map<uint64_t, Cell> cells;
        // Made by the first reset. Gone while the level has to be complete: in the check from the start and when stopped.
        std::unique_ptr<LeanLevel> lean;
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
        // What the search does differently while the front stands still. `way` names what the running exploration
        // does, `ways` counts for each the attempts and those that moved the front.
        classic::Stall stall;
        bool careful = false;
        classic::DeepRuns deepRuns;
        std::optional<classic::Retry> retry;
        std::optional<classic::Steering> steering;
        size_t nextScripted = 0;
        size_t fineCells = 0;
        // How far the memory may grow since checkpoints were dropped for it.
        size_t memoryLimit = 0;
        size_t fineForgottenAt = 0;
        int divergedRetries = 0;
        std::string way = "plain";
        std::map<std::string, std::array<int, 2>> ways;
        buttons::Mask want = 0;
        buttons::Mask held = 0;
        size_t lastDecision = SIZE_MAX;
        // The progress of the level when this exploration started.
        unsigned startedAt = 0;
        // Polish and verify: `found` is the search result, `polished` the accepted inputs so far, `replay`
        // the inputs injected now. Polish tests removing polished[pair] and
        // polished[partner], the next input of the same button.
        std::vector<macro::Input> found;
        unsigned foundFrame = 0;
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
        bool verticalSync = false;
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
}
