#pragma once

#include "core/input.hpp"

#include <Geode/Result.hpp>

#include <cstdint>
#include <string>
#include <vector>

class GJBaseGameLayer;
class GJGameLevel;

namespace macro {
    // Random triggers repeat between attempts only with the same seed.
    inline constexpr uint64_t SEED = 1;

    struct Macro {
        std::vector<Input> inputs;
        uint64_t seed = 0;
    };

    // Makes the reset that is under way lead to the same run each time, whatever was played before.
    void beginRun(GJBaseGameLayer* layer, uint64_t seed);
    // What names the files of a level: its id, or its name for a local level.
    std::string levelKey(GJGameLevel* level);
    geode::Result<> save(GJGameLevel* level, Macro const& macro);
    geode::Result<Macro> load(GJGameLevel* level);
    bool exists(GJGameLevel* level);
}
