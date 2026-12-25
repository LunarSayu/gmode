#include "../src/core/bands.hpp"
#include "test.hpp"

using bands::Band;

TEST(bands_join_across_small_gaps_only) {
    auto joined = bands::join({{3500, 3600}, {-7300, -7000}, {3180, 3220}, {3190, 3200}}, 640);
    CHECK((joined == std::vector<Band>{{-7300, -7000}, {3180, 3600}}));
    CHECK(bands::join({}, 640).empty());
}

TEST(a_player_between_far_apart_bands_is_outside) {
    std::vector<Band> level{{-7300, -7000}, {3180, 3600}};
    CHECK(bands::contain(level, 3400, 150));
    CHECK(bands::contain(level, 3040, 150));
    CHECK(!bands::contain(level, 2500, 150));
    CHECK(!bands::contain(level, 3800, 150));
    CHECK(!bands::contain({}, 0, 150));
}
