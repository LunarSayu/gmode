#pragma once

#include "core/input.hpp"

#include <Geode/Result.hpp>

#include <cstdint>
#include <vector>

class GJGameLevel;

namespace macro {
    // Random triggers repeat between attempts only with the same seed.
    inline constexpr uint64_t SEED = 1;

    struct Macro {
        std::vector<Input> inputs;
        uint64_t seed = 0;
    };

    geode::Result<> save(GJGameLevel* level, Macro const& macro);
    geode::Result<Macro> load(GJGameLevel* level);
    bool exists(GJGameLevel* level);
}
