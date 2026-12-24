#pragma once

#include "core/input.hpp"

#include <Geode/Result.hpp>

#include <cstdint>
#include <string>
#include <vector>

class GJGameLevel;

namespace macro {
    // Random triggers repeat between attempts only with the same seed.
    inline constexpr uint64_t SEED = 1;

    struct Macro {
        std::vector<Input> inputs;
        uint64_t seed = 0;
    };

    // Sets both random states of the game: that of gameplay, and that from which a reset gives every object its variance.
    void seedRandom(uint64_t seed);
    // What names the files of a level: its id, or its name for a local level.
    std::string levelKey(GJGameLevel* level);
    geode::Result<> save(GJGameLevel* level, Macro const& macro);
    geode::Result<Macro> load(GJGameLevel* level);
    bool exists(GJGameLevel* level);
}
