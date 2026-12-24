#include "../src/core/platformer_distance.hpp"
#include "../src/core/platformer_search.hpp"
#include "test.hpp"

#include <array>

using platformer::Archive;
using platformer::DistanceField;
using platformer::Motion;

namespace {
    uint64_t key(Motion const& motion, buttons::Mask held = 0, platformer::Progress progress = {}) {
        std::array players{motion};
        return platformer::cellKey(players, held, progress);
    }
}

TEST(platformer_cell_key_separates_what_matters) {
    Motion base{.x = 105, .y = 45};
    CHECK(key(base) == key({.x = 110, .y = 50}));
    CHECK(key(base) != key({.x = 125, .y = 45}));
    CHECK(key(base) != key({.x = 105, .y = 65}));
    CHECK(key(base) == key(base, buttons::RIGHT));
    CHECK(key(base) != key({.x = 105, .y = 45, .xVelocity = 5}));
    CHECK(key(base) != key({.x = 105, .y = 45, .yVelocity = -5}));
    CHECK(key(base) != key({.x = 105, .y = 45, .kind = 1}));
    CHECK(key(base) != key(base, buttons::JUMP));
    CHECK(key(base) != key(base, 0, {.items = 1}));
    CHECK(key(base) != key(base, 0, {.stage = 1}));
}

TEST(platformer_never_holds_both_directions) {
    std::mt19937_64 random{1};
    buttons::Mask held = 0;
    int seen = 0;
    for (int i = 0; i < 1000; ++i) {
        held = platformer::nextHeld(held, {0.1, 0.1, 0.5}, random);
        CHECK((held & (buttons::LEFT | buttons::RIGHT)) != (buttons::LEFT | buttons::RIGHT));
        seen |= held;
    }
    CHECK(seen == (buttons::JUMP | buttons::LEFT | buttons::RIGHT));
}

TEST(platformer_archive_takes_clearly_shorter_paths) {
    Archive archive;
    CHECK(archive.wants(1, 1, 1000));
    archive.put(1, 1, 10, 1000, 500, 0);
    CHECK(!archive.wants(1, 1, 1000));
    CHECK(!archive.wants(1, 1, 850));
    CHECK(archive.wants(1, 1, 700));
    archive.put(1, 1, 10, 700, 500, 0);
    CHECK(archive.size() == 1);
    CHECK(archive.live() == 1);
}

TEST(platformer_archive_prefers_unexplored_sectors) {
    Archive archive;
    std::mt19937_64 random{1};
    for (uint64_t i = 0; i < 50; ++i) {
        archive.put(i, i, 1, 10, 100, 0);
    }
    archive.put(100, 100, 2, 10, 100, 0);
    int lonely = 0;
    for (int i = 0; i < 100; ++i) {
        lonely += archive.pick(random) == 100;
    }
    // One cell out of 51, but one sector out of two.
    CHECK(lonely > 30);
}

TEST(platformer_archive_evicts_but_keeps_every_sector) {
    Archive archive;
    std::mt19937_64 random{1};
    CHECK(!archive.pick(random));
    for (uint64_t i = 0; i < 90; ++i) {
        archive.put(i, i, 1, 10, 100, 0);
    }
    for (uint64_t i = 90; i < 101; ++i) {
        archive.put(i, i, i, 10, 100, 0);
    }
    CHECK(archive.evict(101).empty());
    auto forgotten = archive.evict(50);
    CHECK(forgotten.size() == 101 - 40);
    CHECK(archive.live() == 40);
    for (auto key : forgotten) {
        CHECK(key < 90);
    }
    for (int i = 0; i < 200; ++i) {
        auto picked = archive.pick(random);
        CHECK(picked && std::ranges::find(forgotten, *picked) == forgotten.end());
    }
}

TEST(platformer_archive_leaves_passed_level_checkpoints) {
    Archive archive;
    std::mt19937_64 random{1};
    archive.put(1, 1, 1, 10, 100, 0);
    archive.put(2, 2, 2, 10, 100, 1);
    int old = 0;
    for (int i = 0; i < 40; ++i) {
        old += archive.pick(random) == 1;
    }
    CHECK(old < 10);
}

TEST(platformer_distance_goes_around_walls) {
    DistanceField field(300, 150);
    // A wall between the two points, open at the top.
    field.block({150, 0, 180, 120});
    field.solve({{270, 0, 299, 29}});
    CHECK(field.at(285, 15) == 0);
    CHECK(field.at(15, 15) > 270 + 2 * 120);
    CHECK(field.at(15, 15) != DistanceField::UNREACHABLE);
}

TEST(platformer_distance_prefers_floors_to_the_sky) {
    DistanceField field(300, 600);
    field.solve({{270, 0, 299, 29}});
    // Along the ground each step costs a tile, high up four.
    CHECK(field.at(15, 15) == 270);
    CHECK(field.at(15, 585) > field.at(15, 15) + 570);
}

TEST(platformer_distance_follows_teleports) {
    DistanceField field(300, 90);
    field.block({150, 0, 180, 119});
    field.solve({{270, 0, 299, 29}});
    CHECK(field.at(15, 15) == DistanceField::UNREACHABLE);
    DistanceField linked(300, 90);
    linked.block({150, 0, 180, 119});
    linked.link(45, 15, 225, 15);
    linked.solve({{270, 0, 299, 29}});
    CHECK(linked.at(15, 15) != DistanceField::UNREACHABLE);
}

TEST(platformer_cell_key_sees_a_door_move) {
    Motion player{.x = 8265, .y = 705};
    auto state = [&](platformer::Movable const& object) {
        uint64_t level = 0;
        platformer::addState(level, 3, object, player);
        return level;
    };
    platformer::Movable door{.x = 8295, .y = 727, .startX = 8295, .startY = 727};
    CHECK(state(door) == 0);
    door.y = 697;
    CHECK(state(door) != 0);
    auto halfway = state(door);
    door.y = 667;
    CHECK(state(door) != halfway);
    CHECK(state({.x = 8295, .y = 727, .startX = 8295, .startY = 727, .disabled = true}) != 0);
    CHECK(state({.x = 9000, .y = 697, .startX = 9000, .startY = 727}) == 0);
    std::array players{player};
    CHECK(platformer::cellKey(players, 0, {}) != platformer::cellKey(players, 0, {}, halfway));
}

TEST(platformer_archive_waits_on_the_ground_with_something_under_way) {
    Archive archive;
    std::mt19937_64 random{1};
    archive.put(1, 1, 1, 10, 100, 0, {.standing = false, .pending = true});
    CHECK(!archive.pick(random, 0, true));
    archive.put(2, 2, 2, 10, 100, 0, {.standing = true, .pending = true, .waited = 2});
    archive.put(3, 3, 3, 10, 100, 0, {.standing = true, .pending = false});
    int chosen = 0;
    for (int i = 0; i < 100; ++i) {
        chosen += archive.pick(random, 0, true) == 2;
    }
    CHECK(chosen > 80);
    CHECK(archive.waited(2) == 2);
}

TEST(platformer_waiting_makes_new_cells_in_the_same_sector) {
    Motion player{.x = 8265, .y = 705};
    std::array players{player};
    CHECK(platformer::cellKey(players, 0, {}) != platformer::cellKey(players, 0, {.waited = 1}));
    CHECK(platformer::sectorKey(player, {}) == platformer::sectorKey(player, {.waited = 1}));
}

TEST(platformer_archive_limits_the_states_of_a_place) {
    Archive archive;
    for (uint64_t state = 0; state < platformer::STATES_PER_PLACE; ++state) {
        CHECK(archive.wants(state, 7, 100));
        archive.put(state, 7, 1, 100, 500, 0);
    }
    CHECK(!archive.wants(99, 7, 100));
    CHECK(archive.wants(99, 8, 100));
    CHECK(archive.places() == 1);
}

TEST(platformer_distance_shows_its_way) {
    DistanceField field(300, 150);
    field.block({150, 0, 180, 120});
    field.solve({{270, 0, 299, 29}});
    auto way = field.way(15, 15);
    CHECK(way.size() > 10);
    CHECK(way.front().distance == field.at(15, 15));
    CHECK(way.back().distance == 0);
    CHECK(std::ranges::any_of(way, [](auto const& point) { return point.y > 120; }));
}

TEST(platformer_spot_ignores_how_the_player_moves) {
    Motion standing{.x = 105, .y = 45};
    Motion running{.x = 110, .y = 45, .xVelocity = 5, .yVelocity = 3};
    CHECK(platformer::spotKey(standing, {}) == platformer::spotKey(running, {}));
    CHECK(platformer::spotKey(standing, {}) != platformer::spotKey({.x = 145, .y = 45}, {}));
}

TEST(platformer_distance_stays_out_from_under_the_floor) {
    DistanceField field(300, 300);
    field.block({0, 120, 270, 150});
    field.block({150, 150, 180, 300});
    field.solve({{15, 165, 45, 195}});
    // Under the floor and back up past its end would be the way round the wall.
    CHECK(field.at(285, 165) != DistanceField::UNREACHABLE);
    field = DistanceField(300, 300);
    field.block({0, 120, 299, 150});
    field.block({150, 150, 180, 330});
    field.sealBelowFloors();
    field.solve({{15, 165, 45, 195}});
    CHECK(field.at(285, 165) == DistanceField::UNREACHABLE);
}

TEST(platformer_keys_tell_what_has_been_operated) {
    Motion player{.x = 105, .y = 45};
    std::array players{player};
    uint64_t first = 0;
    platformer::addOperated(first, 3);
    platformer::addOperated(first, 8);
    uint64_t second = 0;
    platformer::addOperated(second, 8);
    platformer::addOperated(second, 3);
    CHECK(first == second);
    CHECK(platformer::cellKey(players, 0, {}) != platformer::cellKey(players, 0, {.operated = first}));
    CHECK(platformer::spotKey(player, {}) != platformer::spotKey(player, {.operated = first}));
    CHECK(platformer::sectorKey(player, {}) != platformer::sectorKey(player, {.switched = 2}));
}

TEST(platformer_sectors_do_not_tell_every_combination_apart) {
    Motion player{.x = 105, .y = 45};
    CHECK(platformer::sectorKey(player, {.items = 1, .operated = 5, .switched = 1, .collected = 5}) ==
        platformer::sectorKey(player, {.items = 2, .operated = 9, .switched = 1, .collected = 6}));
    CHECK(platformer::sectorKey(player, {.collected = 3}) != platformer::sectorKey(player, {.collected = 40}));
}

TEST(platformer_archive_prefers_operated_ways_when_stuck) {
    Archive archive;
    std::mt19937_64 random{1};
    archive.put(1, 1, 1, 10, 100, 0);
    archive.put(2, 2, 2, 10, 100, 0, {}, 3);
    int plain = 0;
    for (int i = 0; i < 100; ++i) {
        plain += archive.pick(random, platformer::STUCK_PATIENCE + 1) == 1;
    }
    CHECK(plain < 30);
}

TEST(platformer_moves_jump_from_taps_to_full_holds) {
    std::mt19937_64 random{1};
    platformer::Moves moves;
    buttons::Mask held = 0;
    int length = 0;
    int taps = 0;
    int full = 0;
    for (int i = 0; i < 20000; ++i) {
        held = moves.next(held, random);
        CHECK((held & (buttons::LEFT | buttons::RIGHT)) != (buttons::LEFT | buttons::RIGHT));
        if (held & buttons::JUMP) {
            ++length;
        } else if (length > 0) {
            taps += length <= 4;
            full += length >= 40;
            length = 0;
        }
    }
    CHECK(taps > 10);
    CHECK(full > 50);
}

TEST(platformer_archive_prefers_the_edge) {
    Archive archive;
    std::mt19937_64 random{1};
    // Three squares in a row and one above the middle: the middle one is surrounded.
    std::pair<int, int> squares[]{{0, 0}, {1, 0}, {2, 0}, {1, 1}};
    for (uint64_t i = 0; i < 4; ++i) {
        archive.put(i, i, i, 10, 100, 0, {.standing = true}, 0, squares[i]);
    }
    int middle = 0;
    for (int i = 0; i < 400; ++i) {
        middle += archive.pick(random) == 1;
    }
    CHECK(middle < 80);
}

TEST(platformer_grid_finds_what_is_near) {
    platformer::Grid grid;
    grid.add(1, 100, 100);
    grid.add(2, 390, 100);
    grid.add(3, 5000, 100);
    grid.add(4, -30, -30);
    std::vector<uint32_t> found;
    grid.around(120, 100, 150, 150, [&](uint32_t id) { found.push_back(id); });
    CHECK(std::ranges::find(found, 1) != found.end());
    CHECK(std::ranges::find(found, 4) != found.end());
    CHECK(std::ranges::find(found, 3) == found.end());
    grid.clear();
    found.clear();
    grid.around(120, 100, 150, 150, [&](uint32_t id) { found.push_back(id); });
    CHECK(found.empty());
}

TEST(platformer_moves_lean_toward_the_finish) {
    std::mt19937_64 random{1};
    platformer::Moves moves;
    buttons::Mask held = 0;
    int left = 0;
    int right = 0;
    for (int i = 0; i < 40000; ++i) {
        held = moves.next(held, random, buttons::RIGHT);
        left += (held & buttons::LEFT) != 0;
        right += (held & buttons::RIGHT) != 0;
    }
    CHECK(right > 2 * left);
    CHECK(left > 0);
}

TEST(platformer_archive_prefers_cells_reached_sooner) {
    Archive archive;
    std::mt19937_64 random{1};
    archive.put(1, 1, 1, 100, 500, 0, {.standing = true});
    archive.put(2, 2, 1, 6000, 500, 0, {.standing = true});
    int soon = 0;
    for (int i = 0; i < 20; ++i) {
        soon += archive.pick(random) == 1;
    }
    CHECK(soon >= 14);
}

TEST(platformer_ride_holds_still_on_what_moves) {
    std::mt19937_64 random{1};
    int rides = 0;
    int still = 0;
    int decisions = 0;
    for (int run = 0; run < 100; ++run) {
        platformer::Ride ride;
        CHECK(!ride.next(false, random));
        for (int i = 0; i < 100; ++i) {
            auto held = ride.next(true, random);
            if (!held) {
                break;
            }
            rides += i == 0;
            ++decisions;
            still += !(*held & (buttons::LEFT | buttons::RIGHT));
            CHECK((*held & (buttons::LEFT | buttons::RIGHT)) != (buttons::LEFT | buttons::RIGHT));
        }
    }
    CHECK(rides > 60 && rides < 100);
    CHECK(still > decisions * 0.8);
}

TEST(platformer_ride_ends_after_stepping_off) {
    std::mt19937_64 random{3};
    platformer::Ride ride;
    while (!ride.next(true, random)) {
        ride = {};
    }
    int after = 0;
    while (after <= platformer::Ride::GRACE && ride.next(false, random)) {
        ++after;
    }
    CHECK(after <= platformer::Ride::GRACE);
    CHECK(!ride.next(false, random));
}

TEST(platformer_distance_crosses_shut_walls_only_without_a_way_around) {
    DistanceField around(300, 300);
    around.block({150, 0, 180, 120}, true);
    around.solve({{270, 0, 299, 29}});
    CHECK(around.at(15, 15) < DistanceField::THROUGH_COST);

    DistanceField through(300, 300);
    through.block({150, 0, 180, 330}, true);
    through.solve({{270, 0, 299, 29}});
    CHECK(through.at(15, 15) > DistanceField::THROUGH_COST);
    CHECK(through.at(15, 15) < 2 * DistanceField::THROUGH_COST);
    CHECK(through.at(135, 15) < through.at(15, 15));
}
