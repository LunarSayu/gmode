#pragma once

#include <algorithm>
#include <cstddef>
#include <map>
#include <set>
#include <vector>

// Finds what has to happen for the coins of a level to be reachable: which item counters have to reach which
// values, and what the player has to touch for that. Walks the trigger chains backwards from the coins.
namespace item_graph {
    // A level object, with the trigger settings that matter here.
    struct Object {
        int id = 0;
        std::vector<int> groups{};
        int target = 0;  // target group, or the target item of an item edit
        int target2 = 0;
        int item = 0;  // item id, or block id of a collision block
        int item2 = 0;
        // Counter triggers: the value compared with. Pickup triggers and collectibles: the amount added.
        int count = 0;
        int mode = 0;  // comparison of an instant count or item compare: 1 is "larger than"
        bool spawnTriggered = false;
        bool touchTriggered = false;
        bool multiTrigger = false;
        bool pickup = false;  // a custom object set up as a collectible
        bool toggles = false;  // a collectible that toggles its target group
        bool player = false;  // a collision trigger that watches a player
        bool activate = false;  // a toggle that turns its group on
    };

    inline constexpr int COIN = 142;
    inline constexpr int USER_COIN = 1329;
    inline constexpr int COLLISION_BLOCK = 1816;

    struct Need {
        int item;
        int count;
        // The player cannot run out of it: it can be had repeatedly, or without touching anything.
        bool unlimited = false;
    };

    // Something the player has to touch. A switch turns a coin on without a counter: `item` is -1.
    struct Source {
        size_t object;
        int item;
        int amount;
        bool repeats;
        int coin = -1;  // index of the coin a switch belongs to
    };

    struct Graph {
        std::vector<Need> needs;
        std::vector<Source> sources;
        // Per coin, in the order given to analyze: the items it needs.
        std::vector<std::vector<int>> coinItems;

        Need const* need(int item) const {
            auto at = std::ranges::find(needs, item, &Need::item);
            return at == needs.end() ? nullptr : &*at;
        }
    };

    namespace detail {
        enum class Role { Other, Action, Counter, Adder, Pickup, Label };

        inline Role roleOf(Object const& object) {
            switch (object.id) {
                case 901: case 1049: case 1268: case 1346: case 1347: case 1594: case 1595: case 1815: case 1912: case 3016:
                    return Role::Action;
                case 1611: case 1811: case 3620:
                    return Role::Counter;
                case 1817: case 3619:
                    return Role::Adder;
                case 1615:
                    return Role::Label;
                case 1275: case 1587: case 1589: case 1598: case 1614:
                    return Role::Pickup;
                default:
                    return object.pickup ? Role::Pickup : Role::Other;
            }
        }

        // Fired by the player: collectibles, touch triggers, toggle orbs and clicks.
        inline bool isPlayerFired(Object const& object) {
            return object.touchTriggered || object.id == 1594 || object.id == 1595 || roleOf(object) == Role::Pickup;
        }

        inline bool shareGroup(Object const& a, Object const& b) {
            return std::ranges::any_of(a.groups, [&](int group) { return std::ranges::find(b.groups, group) != b.groups.end(); });
        }

        struct Walker {
            std::vector<Object> const& objects;
            // Objects that act on a group. Collectibles only do when they toggle it.
            std::multimap<int, size_t> targeting;

            explicit Walker(std::vector<Object> const& all) : objects(all) {
                for (size_t i = 0; i < objects.size(); ++i) {
                    auto const& object = objects[i];
                    auto role = roleOf(object);
                    if (role == Role::Action || role == Role::Counter || (role == Role::Pickup && object.toggles)) {
                        for (int group : {object.target, object.target2}) {
                            if (group > 0) {
                                targeting.emplace(group, i);
                            }
                        }
                    }
                }
            }

            // A counter's icon on screen is a collectible grouped with its label; it is not on the route.
            bool isIcon(Object const& pickup) const {
                return std::ranges::any_of(objects, [&](Object const& label) {
                    return roleOf(label) == Role::Label && label.item == pickup.item && shareGroup(label, pickup);
                });
            }

            // The player's ways to fire a trigger. `automatic` is set if it also fires without the player.
            void firers(size_t index, std::set<size_t>& found, std::set<size_t>& seen, bool& automatic) const {
                if (!seen.insert(index).second) {
                    return;
                }
                auto const& object = objects[index];
                if (object.id == 1815 && object.player) {
                    for (size_t i = 0; i < objects.size(); ++i) {
                        if (objects[i].id == COLLISION_BLOCK && (objects[i].item == object.item || objects[i].item == object.item2)) {
                            found.insert(i);
                        }
                    }
                    return;
                }
                if (isPlayerFired(object)) {
                    found.insert(index);
                    return;
                }
                bool reached = false;
                for (int group : object.groups) {
                    auto [from, to] = targeting.equal_range(group);
                    for (auto it = from; it != to; ++it) {
                        reached = true;
                        firers(it->second, found, seen, automatic);
                    }
                }
                automatic |= !reached && !object.spawnTriggered;
            }

            // Every way to raise an item.
            void addSources(Graph& graph, Need& need) const {
                std::set<size_t> found;
                bool automatic = false;
                for (size_t i = 0; i < objects.size(); ++i) {
                    auto const& object = objects[i];
                    auto role = roleOf(object);
                    int item = object.id == 3619 ? object.target : object.item;
                    if (item != need.item) {
                        continue;
                    }
                    if (role == Role::Pickup && !object.toggles && object.count >= 0 && !isIcon(object)) {
                        graph.sources.push_back({i, item, std::max(object.count, 1), false});
                    } else if (role == Role::Adder && object.count >= 0) {
                        std::set<size_t> seen;
                        firers(i, found, seen, automatic);
                    }
                }
                for (size_t i : found) {
                    auto const& object = objects[i];
                    bool repeats = object.multiTrigger || object.id == 1595 || object.id == COLLISION_BLOCK;
                    graph.sources.push_back({i, need.item, 1, repeats});
                }
                int total = 0;
                bool repeats = false;
                for (auto const& source : graph.sources) {
                    if (source.item == need.item) {
                        total += source.amount;
                        repeats = repeats || source.repeats;
                    }
                }
                // Too few sources in sight means there are ways this walk does not know about.
                need.unlimited = automatic || repeats || total < need.count;
            }
        };
    }

    // `coins` are indices into `objects`.
    inline Graph analyze(std::vector<Object> const& objects, std::vector<size_t> const& coins) {
        using detail::Role;
        detail::Walker walker(objects);
        Graph graph;
        std::vector<Source> switches;
        for (size_t coin : coins) {
            std::vector<int> items;
            // Groups to explain, and whether a counter already lies between them and the coin.
            std::vector<std::pair<int, bool>> queue;
            for (int group : objects[coin].groups) {
                queue.push_back({group, false});
            }
            std::set<int> seen;
            while (!queue.empty()) {
                auto [group, counted] = queue.back();
                queue.pop_back();
                if (!seen.insert(group).second) {
                    continue;
                }
                auto [from, to] = walker.targeting.equal_range(group);
                for (auto it = from; it != to; ++it) {
                    auto const& object = objects[it->second];
                    bool counter = detail::roleOf(object) == Role::Counter;
                    if (counter) {
                        int count = object.count + (object.mode == 1);
                        if (count > 0) {
                            if (std::ranges::find(items, object.item) == items.end()) {
                                items.push_back(object.item);
                            }
                            auto need = std::ranges::find(graph.needs, object.item, &Need::item);
                            if (need == graph.needs.end()) {
                                graph.needs.push_back({object.item, count});
                            } else {
                                need->count = std::max(need->count, count);
                            }
                        }
                    } else if (!counted && detail::isPlayerFired(object) && (object.id != 1049 || object.activate)) {
                        switches.push_back({it->second, -1, 0, object.multiTrigger, static_cast<int>(graph.coinItems.size())});
                    }
                    for (int next : object.groups) {
                        queue.push_back({next, counted || counter});
                    }
                }
            }
            graph.coinItems.push_back(std::move(items));
        }
        for (auto& need : graph.needs) {
            walker.addSources(graph, need);
        }
        graph.sources.insert(graph.sources.end(), switches.begin(), switches.end());
        return graph;
    }
}
