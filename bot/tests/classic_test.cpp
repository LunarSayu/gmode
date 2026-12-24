#include "../src/core/classic_search.hpp"
#include "test.hpp"

using classic::Control;
using classic::DECISION;
using classic::Node;
using classic::Way;
using macro::Input;

namespace {
    uint64_t body(float y, double velocity, bool fine = false) {
        uint64_t key = 0;
        classic::mixBody(key, y, velocity, 0);
        if (fine) {
            classic::mixFine(key, y, velocity);
        }
        return key;
    }

    // Three nodes 40 decisions apart, each reached by one press and one release.
    std::vector<Node> path() {
        std::vector<Node> nodes;
        for (int i = 0; i < 3; ++i) {
            unsigned start = static_cast<unsigned>(i) * 40 * DECISION;
            nodes.push_back({i - 1, static_cast<size_t>(i + 1) * 40, start + 40 * DECISION, 0,
                {{.frame = start + 8, .down = true}, {.frame = start + 80, .down = false}}});
        }
        return nodes;
    }

    auto const anyNode = [](int) { return true; };
}

TEST(fine_cells_split_a_cell_by_height_and_speed) {
    CHECK(body(1, 2) == body(14, 5));
    CHECK(body(1, 2) != body(1, -2));
    CHECK(body(1, 2, true) != body(14, 2, true));
    CHECK(body(1, 2, true) != body(1, 5, true));
    CHECK(body(1, 2, true) == body(2, 2.5, true));
}

TEST(search_is_careful_from_a_stall_until_well_past_it) {
    classic::Stall stall;
    CHECK(!stall.careful(classic::PATIENCE, 500));
    CHECK(stall.careful(classic::PATIENCE + 1, 500));
    CHECK(stall.careful(0, 500 + classic::CAREFUL_STRETCH - 1));
    CHECK(!stall.careful(0, 500 + classic::CAREFUL_STRETCH));
}

TEST(steering_pushes_against_gravity_and_taps) {
    classic::Random random{1};
    // Far below the targets, unless a new one is picked at once.
    auto pushes = [&](Control control, bool upsideDown, bool held) {
        int count = 0;
        for (int i = 0; i < 100; ++i) {
            classic::Steering steering{10000, random};
            count += steering.hold({0, control, upsideDown}, held, random);
        }
        return count;
    };
    CHECK(pushes(Control::Hold, false, true) > 80);
    CHECK(pushes(Control::Hold, true, true) < 20);
    CHECK(pushes(Control::Tap, false, false) > 80);
    CHECK(pushes(Control::Tap, false, true) == 0);
}

TEST(kept_nodes_include_the_way_to_them) {
    auto nodes = path();
    nodes.push_back({0, 60, 240, 0, {}});
    CHECK((classic::withAncestors(nodes, {3}) == std::vector<bool>{true, false, false, true}));
}

TEST(milestones_are_the_first_cells_of_each_stretch) {
    std::vector<classic::Node> nodes{{-1, 0, 0, 0, {}}, {0, 30, 120, 0, {}}, {1, 60, 240, 0, {}}, {2, 90, 360, 0, {}}, {3, 210, 840, 0, {}}};
    std::vector<int> found;
    for (int i = 0; i < 5; ++i) {
        if (classic::isMilestone(nodes, i)) {
            found.push_back(i);
        }
    }
    CHECK((found == std::vector<int>{0, 2, 4}));
}

TEST(retry_replays_the_run_from_a_usable_node) {
    auto nodes = path();
    std::vector<Input> last{{.frame = 125 * DECISION, .down = true}};
    classic::DeepRuns runs;
    classic::Random random{1};
    CHECK(!runs.retry(nodes, anyNode, 1, random));
    runs.add(2, 130, 0, last, 1);
    std::array<int, 3> seen{};
    for (int i = 0; i < 300; ++i) {
        auto retry = runs.retry(nodes, anyNode, 1, random);
        CHECK(retry && retry->end == 130 && std::ranges::is_sorted(retry->script, {}, &Input::frame));
        ++seen[static_cast<size_t>(retry->way)];
        if (retry->way == Way::Vary) {
            CHECK(retry->until == 130 * DECISION);
            continue;
        }
        CHECK(nodes[retry->node].frame <= retry->until);
        size_t expected = 1 + 2 * static_cast<size_t>(2 - retry->node);
        CHECK(retry->script.size() == expected);
        CHECK(retry->script.back() == last.back());
    }
    CHECK(std::ranges::min(seen) > 50);
    auto fromFirst = runs.retry(nodes, [](int node) { return node == 0; }, 1, random);
    CHECK(fromFirst && fromFirst->node == 0);
    CHECK(!runs.retry(nodes, [](int) { return false; }, 1, random));
}

TEST(deep_runs_keep_the_deepest_and_prefer_coins) {
    classic::DeepRuns runs;
    runs.add(0, 100, 0, {}, 1);
    runs.add(0, 50, 0, {}, 2);
    CHECK(runs.size() == 1);
    runs.add(0, 200, 0, {}, 3);
    CHECK(runs.size() == 1 && runs.deepestDecision() == 200);
    runs.add(0, 90, 1, {}, 4);
    CHECK(runs.size() == 1 && runs.deepestDecision() == 90);
    runs.add(0, 300, 0, {}, 5);
    CHECK(runs.deepestDecision() == 90);
    for (int i = 0; i < 500; ++i) {
        runs.add(0, 90, 1, {}, 6);
    }
    CHECK(runs.size() < 100);
}
