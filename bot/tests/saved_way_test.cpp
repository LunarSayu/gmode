#include "../src/core/classic_search.hpp"
#include "../src/core/saved_way.hpp"
#include "test.hpp"

using macro::Input;

namespace {
    saved_way::Way sample() {
        return {.level = 0xfedcba9876543210, .coins = true, .portals = true, .collected = 2, .reach = 9600, .percent = 74,
            .inputs = {{40, 1, false, true}, {48, 1, false, false}, {60, 1, true, true}},
            .marks = {{32, 105.5f, 15}, {64, 210.25f, -30.5f}},
            .required = 1, .droppedPortals = {{915, 225.5f}, {915, 45}}, .passableCoins = {{4005.25f, 135}}};
    }
}

TEST(inputs_to_a_node_join_the_chain_from_the_start) {
    std::vector<classic::Node> nodes{
        {-1, 8, 32, 1, {{4, 1, false, true}}},
        {0, 16, 64, 2, {{40, 1, false, false}}},
        {0, 16, 64, 3, {{44, 1, false, false}}},
        {1, 24, 96, 4, {{80, 1, false, true}}},
    };
    CHECK((classic::chain(nodes, 3) == std::vector<int>{0, 1, 3}));
    CHECK((classic::inputsTo(nodes, 3) == std::vector<Input>{{4, 1, false, true}, {40, 1, false, false}, {80, 1, false, true}}));
    CHECK(classic::inputsTo(nodes, -1).empty());
}

TEST(saved_way_survives_writing_and_reading) {
    auto way = sample();
    CHECK(saved_way::parse(saved_way::serialize(way)) == way);
    way.inputs.clear();
    way.marks.clear();
    way.droppedPortals.clear();
    way.passableCoins.clear();
    CHECK(saved_way::parse(saved_way::serialize(way)) == way);
}

TEST(saved_way_reads_windows_line_ends) {
    auto text = saved_way::serialize(sample());
    for (size_t at = 0; (at = text.find('\n', at)) != std::string::npos; at += 2) {
        text.insert(at, 1, '\r');
    }
    CHECK(saved_way::parse(text) == sample());
}

TEST(saved_way_still_reads_files_without_concessions) {
    auto way = saved_way::parse("gmode-way 2\n7 0 1 0 96 3 1 1\n40 1 0 1\n32 105.5 15\n");
    CHECK(way && way->level == 7 && way->reach == 96 && way->inputs.size() == 1 && way->marks.size() == 1);
    CHECK(way && way->required == -1 && way->droppedPortals.empty() && way->passableCoins.empty());
}

TEST(saved_way_names_objects_by_where_they_start) {
    auto points = saved_way::parse(saved_way::serialize(sample()))->droppedPortals;
    CHECK(saved_way::contains(points, 915, 225.5f));
    CHECK(saved_way::contains(points, 915.25f, 45));
    CHECK(!saved_way::contains(points, 915, 135));
    CHECK(!saved_way::contains({}, 915, 45));
}

TEST(saved_way_rejects_damaged_files) {
    auto text = saved_way::serialize(sample());
    CHECK(!saved_way::parse(""));
    CHECK(!saved_way::parse("gmode-queue 2\n"));
    for (size_t length = 0; length < text.size(); ++length) {
        CHECK(!saved_way::parse(text.substr(0, length)));
    }
}

TEST(saved_way_fits_only_its_level_and_options) {
    auto way = sample();
    CHECK(saved_way::fits(way, way.level, true, true));
    CHECK(saved_way::fits(way, way.level, true, false));
    CHECK(!saved_way::fits(way, way.level + 1, true, true));
    CHECK(!saved_way::fits(way, way.level, false, true));
    way.portals = false;
    CHECK(!saved_way::fits(way, way.level, true, true));
    CHECK(saved_way::fits(way, way.level, true, false));
}

TEST(saved_way_is_beaten_by_more_coins_or_a_longer_way) {
    auto old = sample();
    auto way = old;
    CHECK(!saved_way::beats(way, old));
    way.reach = old.reach + 4;
    CHECK(saved_way::beats(way, old));
    way.collected = old.collected - 1;
    CHECK(!saved_way::beats(way, old));
    way.collected = old.collected + 1;
    way.reach = 4;
    CHECK(saved_way::beats(way, old));
}
