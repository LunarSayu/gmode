#include "../src/core/item_graph.hpp"
#include "test.hpp"

using item_graph::Object;

namespace {
    // Objects of the game's levels 21 (Fingerdash), 22 (Dash) and 20 (Deadlocked), reduced to what matters.
    Object coin(std::vector<int> groups) {
        return {.id = item_graph::COIN, .groups = std::move(groups)};
    }

    Object pickup(std::vector<int> groups) {
        return {.id = 1614, .groups = std::move(groups), .item = 1};
    }

    Object move(std::vector<int> groups, int target) {
        return {.id = 901, .groups = std::move(groups), .target = target, .spawnTriggered = true};
    }

    Object instantCount(int count, int mode, int target) {
        return {.id = 1811, .target = target, .item = 1, .count = count, .mode = mode};
    }

    Object spawn(std::vector<int> groups, int target) {
        return {.id = 1268, .groups = std::move(groups), .target = target, .spawnTriggered = true};
    }

    Object touchSpawn(std::vector<int> groups, int target) {
        return {.id = 1268, .groups = std::move(groups), .target = target, .touchTriggered = true};
    }

    Object adder(std::vector<int> groups, int item) {
        return {.id = 1817, .groups = std::move(groups), .item = item, .count = 1, .spawnTriggered = true};
    }

    int countSources(item_graph::Graph const& graph, int item) {
        return static_cast<int>(std::ranges::count(graph.sources, item, &item_graph::Source::item));
    }
}

TEST(fingerdash_third_coin_needs_ten_pickups) {
    std::vector<Object> objects{coin({}), coin({}), coin({259}), move({222}, 259), instantCount(10, 2, 222),
        // Running out of time for the pickups only plays an effect: these counters are not on the way to the coin.
        instantCount(1, 2, 225), instantCount(10, 0, 226), spawn({225}, 224), move({224, 226}, 221),
        // The counter on screen: an icon that is a collectible itself, next to its label.
        pickup({221}), {.id = 1615, .groups = {221, 223}, .item = 1}};
    for (int i = 0; i < 10; ++i) {
        objects.push_back(pickup({227}));
    }
    auto graph = item_graph::analyze(objects, {0, 1, 2});
    CHECK(graph.needs.size() == 1);
    CHECK(graph.need(1) && graph.need(1)->count == 10 && !graph.need(1)->unlimited);
    CHECK(countSources(graph, 1) == 10);
    CHECK(graph.coinItems[0].empty() && graph.coinItems[1].empty());
    CHECK((graph.coinItems[2] == std::vector<int>{1}));
}

TEST(dash_coins_need_touched_blocks_and_clicks) {
    std::vector<Object> objects{coin({555}), coin({531}), coin({537}),
        // Coin 1: five blocks on the floor each add one to item 2, and five raise the coin.
        move({553}, 555), {.id = 1611, .target = 553, .item = 2, .count = 5}, adder({544}, 2), adder({147}, 2),
        spawn({150}, 544), spawn({140}, 544), spawn({155}, 544), spawn({164}, 544), touchSpawn({}, 150),
        touchSpawn({}, 140), touchSpawn({}, 155), touchSpawn({}, 164), touchSpawn({}, 147),
        // The blocks in between are traps: nothing they spawn adds to the item.
        touchSpawn({}, 540),
        // Coin 3: six clicks, counted by item 1, turn it on.
        {.id = 1049, .groups = {538}, .target = 537, .spawnTriggered = true, .activate = true}, spawn({534}, 538),
        {.id = 3620, .groups = {533, 535}, .target = 534, .item = 1, .count = 6, .spawnTriggered = true},
        adder({533, 535}, 1), {.id = 1595, .groups = {535}, .target = 533}};
    auto graph = item_graph::analyze(objects, {0, 1, 2});
    CHECK(graph.need(2) && graph.need(2)->count == 5 && !graph.need(2)->unlimited);
    CHECK(countSources(graph, 2) == 5);
    CHECK(graph.need(1) && graph.need(1)->count == 6 && graph.need(1)->unlimited);
    CHECK(countSources(graph, 1) == 1);
    CHECK((graph.coinItems[0] == std::vector<int>{2}));
    CHECK(graph.coinItems[1].empty());
    CHECK((graph.coinItems[2] == std::vector<int>{1}));
}

TEST(a_touch_toggle_is_a_switch_of_its_coin) {
    std::vector<Object> objects{coin({84}), coin({}),
        {.id = 1049, .target = 84, .touchTriggered = true, .activate = true},
        // Turning the coin off is nothing to aim for.
        {.id = 1049, .target = 84, .touchTriggered = true}};
    auto graph = item_graph::analyze(objects, {0, 1});
    CHECK(graph.needs.empty());
    CHECK(graph.sources.size() == 1);
    CHECK(graph.sources[0].item == -1 && graph.sources[0].coin == 0 && graph.sources[0].object == 2);
}

TEST(larger_than_needs_one_more_and_unknown_sources_never_run_out) {
    std::vector<Object> objects{coin({5}), instantCount(3, 1, 5), pickup({})};
    auto graph = item_graph::analyze(objects, {0});
    CHECK(graph.need(1) && graph.need(1)->count == 4 && graph.need(1)->unlimited);
}

TEST(levels_without_counters_give_an_empty_graph) {
    std::vector<Object> objects{coin({}), coin({7}), move({}, 7), pickup({})};
    auto graph = item_graph::analyze(objects, {0, 1});
    CHECK(graph.needs.empty());
    CHECK(graph.sources.empty());
}
