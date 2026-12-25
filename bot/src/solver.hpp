#pragma once

#include "core/input.hpp"

#include <vector>

// Finds inputs that beat the current level by itself, exploring from practice checkpoints.
// The result is saved as a macro and played back from the start.
namespace solver {
    struct Options {
        // Only a run that collects every coin of the level counts.
        bool coins = false;
        // Flying past a game mode, gravity, size, speed or dual portal counts as a death.
        bool portals = true;
        // Seconds of search before settling for fewer coins, and then before giving up. 0 is no limit.
        int timeLimit = 0;
        // Starts by replaying the way an earlier search of this level saved, if there is one.
        bool fromSaved = true;
    };

    enum class Outcome { None, Running, Solved, GaveUp, Stopped };

    struct Progress {
        int percent = 0;
        int best = 0;
        int attempts = 0;
        int coins = 0;
        int requiredCoins = 0;
        double seconds = 0;
        // How far the item counters that open the coins are filled.
        int items = 0;
        int requiredItems = 0;
    };

    bool active();
    // Whether this is the last replay of a found path, under the conditions of the playback.
    bool verifying();
    // How the last search ended. After Solved the bot plays the found inputs back.
    Outcome outcome();
    Progress progress();
    void start(Options options);
    // Checks these inputs as if a search had just found them, and plays them back.
    void recheck(std::vector<macro::Input> inputs);
    // Keeps what was found: resume() goes on from it while the player stays in the level.
    void stop();
    bool canResume();
    void resume(int timeLimit);
    // How far the saved way of this level leads that a search with these options would start from. 0 if none.
    int savedPercent(Options options);
}
