#include "goals.hpp"

#include <cmath>

using namespace geode::prelude;

namespace solver::detail {
    namespace {
        // Cells up to this far before the next missing coin and at its height get picked up to
        // 1 + COIN_PULL times more often, so the search heads for secret paths.
        constexpr float COIN_LOOKAHEAD = 900;
        constexpr double COIN_PULL = 20;
        constexpr float COIN_HEIGHT = 45;
        // A gate is proven once a run that passed it lives on GATE_PROOF units further. Until then,
        // GATE_PATIENCE misses drop it as decoration or a trap off the route.
        constexpr float GATE_PROOF = 900;
        constexpr int GATE_PATIENCE = 1000;
        // A player is outside the level with nothing to touch this near. Triggers can bring a level from elsewhere, so what
        // counts is where the objects are at the moment, this far behind and ahead.
        constexpr float OUTSIDE_MARGIN = 150;
        constexpr float SEEN_BEHIND = 600;
        constexpr float SEEN_AHEAD = 900;
        // Between two objects up to two screens apart is inside too.
        constexpr float SEEN_GAP = 640;
        // One look holds for this stretch of the level, and for whoever seems outside this many attempts.
        constexpr float SEEN_STRETCH = 100;
        constexpr int SEEN_ATTEMPTS = 200;
        // Hazards wider than this close the void off.
        constexpr float SLAB_WIDTH = 300;
        // Being outside is held against runs only this long.
        constexpr int OUTSIDE_PATIENCE = 6000;

        // Portals this far above or below the player are off the screen: on another floor of a level that turns back,
        // or parts stored off the route. They still get a few tries.
        constexpr float GATE_FAR = 350;
        constexpr int GATE_FAR_PATIENCE = 50;
        // Without progress for GATE_STUCK attempts the gate at the front is a likely reason.
        constexpr int GATE_STUCK = 2000;
        constexpr int GATE_STUCK_PATIENCE = 150;
        // A gate some run has flown through can be reached, so it is no decoration. It may still be a trap.
        constexpr int GATE_REACHED_PATIENCE = 10000;
        // A source counts as passed this far behind the player: what it triggers may act a few ticks later.
        constexpr float SOURCE_GRACE = 90;
        // Where passing a coin may not lose it (turning gameplay, switches), this many runs ended for it without
        // any run collecting it stop that rule.
        constexpr int COIN_PATIENCE = 3000;

        // GD picks up coins and enters portals when a player's rect touches them.
        // The rect of the player object itself can run away from where the player is, 100 units and more on Orbit. The game
        // does not go by that.
        CCRect rectOf(PlayerObject* player) {
            auto size = player->getObjectRect().size;
            return {player->m_position.x - size.width / 2, player->m_position.y - size.height / 2, size.width, size.height};
        }

        bool touches(PlayLayer* layer, GameObject* object) {
            auto rect = object->getObjectRect();
            return rectOf(layer->m_player1).intersectsRect(rect) ||
                (layer->m_gameState.m_isDualMode && rectOf(layer->m_player2).intersectsRect(rect));
        }

        // The speed a portal gives, 0 if it is no speed portal: those share their type with triggers. At another speed
        // everything that moves comes too early or too late.
        float speedOf(GameObject* object) {
            switch (object->m_objectID) {
                case 200: return 0.7f;
                case 201: return 0.9f;
                case 202: return 1.1f;
                case 203: return 1.3f;
                case 1334: return 1.6f;
                default: return 0;
            }
        }

        bool passes(PlayLayer* layer, GameObject* portal) {
            float speed = speedOf(portal);
            return touches(layer, portal) && (speed == 0 || std::abs(layer->m_player1->m_playerSpeed - speed) < 0.05f);
        }

        bool isRoutePortal(GameObject* object) {
            switch (object->getType()) {
                case GameObjectType::InverseGravityPortal:
                case GameObjectType::NormalGravityPortal:
                case GameObjectType::GravityTogglePortal:
                case GameObjectType::CubePortal:
                case GameObjectType::ShipPortal:
                case GameObjectType::BallPortal:
                case GameObjectType::UfoPortal:
                case GameObjectType::WavePortal:
                case GameObjectType::RobotPortal:
                case GameObjectType::SpiderPortal:
                case GameObjectType::SwingPortal:
                case GameObjectType::RegularSizePortal:
                case GameObjectType::MiniSizePortal:
                case GameObjectType::DualPortal:
                case GameObjectType::SoloPortal:
                    return true;
                default:
                    return speedOf(object) > 0;
            }
        }
    }

    int collectedCoins() {
        return std::min(static_cast<int>(s.pickedCoins.size()), MAX_COINS);
    }
    
    namespace {
        item_graph::Object describe(GameObject* object) {
            item_graph::Object info{.id = object->m_objectID};
            auto type = object->getType();
            if (type == GameObjectType::SecretCoin || type == GameObjectType::UserCoin) {
                info.id = item_graph::COIN;
            }
            for (int i = 0; object->m_groups && i < object->m_groupCount; ++i) {
                info.groups.push_back((*object->m_groups)[i]);
            }
            auto* effect = typeinfo_cast<EffectGameObject*>(object);
            if (!effect) {
                return info;
            }
            info.target = effect->m_targetGroupID;
            info.target2 = effect->m_centerGroupID;
            info.item = effect->m_itemID;
            info.item2 = effect->m_itemID2;
            info.spawnTriggered = effect->m_isSpawnTriggered;
            info.touchTriggered = effect->m_isTouchTriggered;
            info.multiTrigger = effect->m_isMultiTriggered;
            info.pickup = effect->m_collectibleIsPickupItem && !effect->m_isNoTouch;
            info.toggles = effect->m_collectibleIsToggleTrigger;
            info.player = effect->m_targetPlayer1 || effect->m_targetPlayer2;
            info.activate = effect->m_activateGroup;
            info.count = effect->m_subtractCount ? -1 : 1;
            if (auto* counter = typeinfo_cast<CountTriggerGameObject*>(effect)) {
                info.count = counter->m_pickupCount;
                info.mode = info.id == 1811 && counter->m_pickupTriggerMode == 1;
            } else if (auto* compare = typeinfo_cast<ItemTriggerGameObject*>(effect); compare && info.id == 3620) {
                info.count = static_cast<int>(compare->m_mod2);
                info.mode = compare->m_resultType3 == 1;
            }
            return info;
        }

        void buildGraph(GJBaseGameLayer* layer) {
            std::vector<item_graph::Object> infos;
            std::vector<GameObject*> objects;
            std::vector<size_t> coins;
            for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
                auto info = describe(object);
                if (info.id == item_graph::COIN) {
                    coins.push_back(infos.size());
                }
                auto* effect = typeinfo_cast<EffectGameObject*>(object);
                s.turns = s.turns || info.id == 1917 || info.id == 2900 || (effect && effect->m_isReverse);
                infos.push_back(std::move(info));
                objects.push_back(object);
            }
            // analyze numbers the coins in this order.
            s.coinObjects.clear();
            for (size_t coin : coins) {
                s.coinObjects.push_back(objects[coin]);
            }
            s.graph = item_graph::analyze(infos, coins);
            for (auto const& source : s.graph.sources) {
                s.sourceObjects.push_back(objects[source.object]);
            }
            for (size_t i = 0; i < coins.size(); ++i) {
                std::string items;
                for (int item : s.graph.coinItems[i]) {
                    items += fmt::format(" {}", item);
                }
                log::info("solver goals: coin {} at {:.0f},{:.0f} needs items [{}]", i + 1, s.coinObjects[i]->getPositionX(),
                    s.coinObjects[i]->getPositionY(), items);
            }
            for (auto const& need : s.graph.needs) {
                s.requiredItems += need.count;
                log::info("solver goals: item {} has to reach {}{}", need.item, need.count, need.unlimited ? " (cannot run out)" : "");
            }
            for (size_t i = 0; i < s.graph.sources.size(); ++i) {
                auto const& source = s.graph.sources[i];
                log::info("solver goals:   source of item {}: object {} at {:.0f},{:.0f}, amount {}, repeats {}, coin {}", source.item,
                    s.sourceObjects[i]->m_objectID, s.sourceObjects[i]->getPositionX(), s.sourceObjects[i]->getPositionY(),
                    source.amount, source.repeats, source.coin + 1);
            }
            log::info("solver goals: gameplay turns {}, two players {}", s.turns, layer->m_levelSettings->m_twoPlayerMode);
        }

        int itemCount(GJBaseGameLayer* layer, int item) {
            auto const& counts = layer->m_effectManager->m_itemCountMap;
            auto at = counts.find(item);
            return at == counts.end() ? 0 : at->second;
        }

        bool behind(GameObject* object, float x) {
            return object->getObjectRect().getMaxX() < x;
        }

        // Too little of an item is left ahead for the coin to open.
        bool starved(GJBaseGameLayer* layer, size_t coin, float x) {
            for (int item : s.graph.coinItems[coin]) {
                auto* need = s.graph.need(item);
                if (need->unlimited) {
                    continue;
                }
                int reachable = itemCount(layer, item);
                for (size_t i = 0; i < s.graph.sources.size(); ++i) {
                    if (s.graph.sources[i].item == item && !behind(s.sourceObjects[i], x - SOURCE_GRACE)) {
                        reachable += s.graph.sources[i].amount;
                    }
                }
                if (reachable < need->count) {
                    return true;
                }
            }
            return false;
        }

        // The coin is off and every switch that turns it on lies behind.
        bool switchedOff(size_t coin, float x) {
            bool any = false;
            for (size_t i = 0; i < s.graph.sources.size(); ++i) {
                auto const& source = s.graph.sources[i];
                if (source.coin != static_cast<int>(coin)) {
                    continue;
                }
                if (source.repeats || !behind(s.sourceObjects[i], x - SOURCE_GRACE)) {
                    return false;
                }
                any = true;
            }
            return any && s.coinObjects[coin]->m_isGroupDisabled;
        }
    }

    void findCoins(GJBaseGameLayer* layer) {
        s.coinObjects.clear();
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            auto type = object->getType();
            if (type == GameObjectType::SecretCoin || type == GameObjectType::UserCoin) {
                s.coinObjects.push_back(object);
            }
        }
        if (s.coins) {
            buildGraph(layer);
        }
        s.coinMisses.assign(s.coinObjects.size(), 0);
    }

    int itemScore(GJBaseGameLayer* layer) {
        int score = 0;
        for (auto const& need : s.graph.needs) {
            score += std::clamp(itemCount(layer, need.item), 0, need.count);
        }
        return score;
    }

    int heading(PlayerObject* player) {
        return player->m_isSideways ? 0 : player->m_isGoingLeft ? -1 : 1;
    }

    // A run that loses more coins than the level has to spare can no longer collect them all and counts as a
    // death. Losing is only judged while going right: reversed and rotated stretches may lead back to a coin.
    void checkCoins(PlayLayer* layer) {
        float x = rectOf(layer->m_player1).getMinX();
        bool judged = !layer->m_isPlatformer && heading(layer->m_player1) == 1;
        int spare = static_cast<int>(s.coinObjects.size()) - s.requiredCoins;
        std::vector<size_t> lost;
        for (size_t i = 0; i < s.coinObjects.size(); ++i) {
            auto* coin = s.coinObjects[i];
            if (std::find(s.pickedCoins.begin(), s.pickedCoins.end(), coin) != s.pickedCoins.end()) {
                continue;
            }
            // Triggers move coins in and toggle them on and off: a coin counts only if touched while enabled.
            if (!coin->m_isGroupDisabled && touches(layer, coin)) {
                s.pickedCoins.push_back(coin);
                s.coinMisses[i] = -1;
            } else if (judged && s.coinMisses[i] < COIN_PATIENCE &&
                (behind(coin, x) || (!s.graph.sources.empty() && (starved(layer, i, x) || switchedOff(i, x))))) {
                lost.push_back(i);
            }
        }
        if (static_cast<int>(lost.size()) > spare) {
            s.died = true;
            s.cause = "left a coin behind";
            for (size_t coin : lost) {
                if ((s.turns || switchedOff(coin, x)) && s.coinMisses[coin] >= 0 && ++s.coinMisses[coin] == COIN_PATIENCE) {
                    log::info("solver: no run collected coin {}, passing it no longer ends a run", coin + 1);
                }
            }
        }
        if (s.requiredItems > 0) {
            if (int score = itemScore(layer); score > s.bestItems) {
                s.bestItems = score;
                log::info("solver: items {} of {} at {:.1f}%, x {:.0f}, attempt {}", score, s.requiredItems,
                    layer->getCurrentPercent(), x, s.attempts);
            }
        }
    }

    bool hasAllCoins() {
        return !s.coins || collectedCoins() >= s.requiredCoins;
    }
    
    bool sameCoins(std::vector<GameObject*> const& coins) {
        return s.pickedCoins.size() == coins.size() &&
            std::ranges::all_of(coins, [](GameObject* coin) { return std::ranges::find(s.pickedCoins, coin) != s.pickedCoins.end(); });
    }

    double coinPull(Cell const& cell) {
        // The nearest target ahead: offsets along the way the cell is going and across it. In rotated
        // gameplay the way is vertical and either direction counts.
        float along = 0;
        float across = 0;
        bool found = false;
        auto consider = [&](GameObject* target) {
            auto offset = target->getPosition() - cell.position;
            float ahead = cell.heading == 0 ? std::abs(offset.y) : offset.x * static_cast<float>(cell.heading);
            if (ahead > 0 && (!found || ahead < along)) {
                along = ahead;
                across = std::abs(cell.heading == 0 ? offset.x : offset.y);
                found = true;
            }
        };
        auto taken = [&](GameObject* coin) { return std::ranges::find(cell.coins, coin) != cell.coins.end(); };
        for (auto* coin : s.coinObjects) {
            if (!taken(coin)) {
                consider(coin);
            }
        }
        for (size_t i = 0; i < s.graph.sources.size(); ++i) {
            int coin = s.graph.sources[i].coin;
            if (coin < 0 ? cell.items < s.requiredItems : !taken(s.coinObjects[coin])) {
                consider(s.sourceObjects[i]);
            }
        }
        if (!found || along > COIN_LOOKAHEAD) {
            return 1;
        }
        return 1 + COIN_PULL * std::exp(-across / COIN_HEIGHT);
    }

    bool relaxGoals() {
        if (!s.coins) {
            return false;
        }
        int most = 0;
        for (auto const& [key, cell] : s.cells) {
            if (cell.checkpoint) {
                most = std::max(most, cell.coinCount());
            }
        }
        if (most >= s.requiredCoins) {
            return false;
        }
        log::info("solver: settling for {} of {} coins", most, s.requiredCoins);
        s.requiredCoins = most;
        return true;
    }

    void noteConcessions(saved_way::Way& way) {
        way.required = s.requiredCoins;
        for (auto const& gate : s.gates) {
            for (auto* portal : gate.dropped ? gate.portals : std::vector<GameObject*>{}) {
                way.droppedPortals.push_back({portal->m_startPosition.x, portal->m_startPosition.y});
            }
        }
        for (size_t i = 0; i < s.coinMisses.size(); ++i) {
            if (s.coinMisses[i] >= COIN_PATIENCE) {
                way.passableCoins.push_back({s.coinObjects[i]->m_startPosition.x, s.coinObjects[i]->m_startPosition.y});
            }
        }
    }

    void restoreConcessions(saved_way::Way const& way) {
        auto in = [](std::vector<saved_way::Point> const& points, GameObject* object) {
            return saved_way::contains(points, object->m_startPosition.x, object->m_startPosition.y);
        };
        for (auto& gate : s.gates) {
            gate.dropped = std::ranges::any_of(gate.portals, [&](GameObject* portal) { return in(way.droppedPortals, portal); });
        }
        for (size_t i = 0; i < s.coinMisses.size(); ++i) {
            if (in(way.passableCoins, s.coinObjects[i])) {
                s.coinMisses[i] = COIN_PATIENCE;
            }
        }
        if (s.coins && way.required >= 0) {
            s.requiredCoins = std::min(s.requiredCoins, way.required);
        }
        log::info("solver: as when the way was saved, {} portals of dropped gates, {} passable coins, {} coins required",
            way.droppedPortals.size(), way.passableCoins.size(), s.requiredCoins);
    }

    // The heights of what a player here can touch at the moment.
    std::vector<bands::Band> bandsAt(PlayLayer* layer, float x) {
        std::vector<bands::Band> found;
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            auto type = object->getType();
            if (type == GameObjectType::Decoration || type == GameObjectType::Modifier || object->m_isGroupDisabled) {
                continue;
            }
            auto rect = object->getObjectRect();
            bool slab = type == GameObjectType::Hazard && rect.size.width > SLAB_WIDTH;
            if (!slab && rect.getMaxX() > x - SEEN_BEHIND && rect.getMinX() < x + SEEN_AHEAD) {
                found.push_back({rect.getMinY(), rect.getMaxY()});
            }
        }
        return found;
    }

    bool outsideLevel(PlayLayer* layer) {
        if (s.attempts - s.advancedAt > OUTSIDE_PATIENCE) {
            return false;
        }
        auto position = layer->m_player1->m_position;
        auto [seen, isNew] = s.surroundings.try_emplace(static_cast<int>(position.x / SEEN_STRETCH));
        auto& around = seen->second;
        auto outside = [&] { return !around.bands.empty() && !bands::contain(around.bands, position.y, OUTSIDE_MARGIN); };
        if (isNew || (outside() && s.attempts - around.seenAt > SEEN_ATTEMPTS)) {
            around.seenAt = s.attempts;
            around.bands.append_range(bandsAt(layer, position.x));
            around.bands = bands::join(std::move(around.bands), SEEN_GAP);
        }
        return outside();
    }

    void findGates(PlayLayer* layer) {
        std::vector<GameObject*> portals;
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            if (isRoutePortal(object)) {
                portals.push_back(object);
            }
        }
        std::ranges::sort(portals, {}, [](GameObject* portal) { return portal->getObjectRect().getMinX(); });
        s.gates.clear();
        float start = rectOf(layer->m_player1).getMaxX();
        for (auto* portal : portals) {
            auto rect = portal->getObjectRect();
            if (rect.getMaxX() < start) {
                continue;
            }
            if (!s.gates.empty() && rect.getMinX() <= s.gates.back().right) {
                s.gates.back().right = std::max(s.gates.back().right, rect.getMaxX());
                s.gates.back().portals.push_back(portal);
            } else {
                s.gates.push_back({rect.getMaxX(), {portal}});
            }
        }
    }
    
    // Flying past a gate without touching any of its portals counts as a death.
    void checkGates(PlayLayer* layer) {
        float x = rectOf(layer->m_player1).getMinX();
        bool judged = heading(layer->m_player1) == 1;
        for (size_t i = s.nextGate; i-- > 0 && !s.gates[i].proven;) {
            s.gates[i].proven = !s.gates[i].dropped && x > s.gates[i].right + GATE_PROOF;
        }
        while (s.nextGate < s.gates.size()) {
            auto& gate = s.gates[s.nextGate];
            bool passed = std::ranges::any_of(gate.portals, [&](GameObject* portal) { return passes(layer, portal); });
            gate.reached |= passed;
            if (gate.dropped || passed) {
                ++s.nextGate;
                continue;
            }
            if (!judged || x <= gate.right) {
                return;
            }
            // Triggers switch portals off that belong to another pass of a level that turns back.
            if (std::ranges::all_of(gate.portals, [](GameObject* portal) { return portal->m_isGroupDisabled; })) {
                ++s.nextGate;
                continue;
            }
            s.died = true;
            s.cause = fmt::format("missed portal gate at x {:.0f} ({} portals, first id {} at y {:.0f})", gate.right,
                gate.portals.size(), gate.portals.front()->m_objectID, gate.portals.front()->getPositionY());
            float y = layer->m_player1->m_position.y;
            bool outOfReach = std::ranges::none_of(gate.portals,
                [&](GameObject* portal) { return std::abs(portal->getObjectRect().getMidY() - y) < GATE_FAR; });
            bool stuck = s.attempts - s.advancedAt > GATE_STUCK;
            int patience = gate.reached ? GATE_REACHED_PATIENCE : outOfReach ? GATE_FAR_PATIENCE : stuck ? GATE_STUCK_PATIENCE : GATE_PATIENCE;
            if (!gate.proven && ++gate.misses >= patience) {
                gate.dropped = true;
                auto* portal = gate.portals.front();
                log::info("solver: dropped the portal gate at {:.0f}%: {} portals, type {} at y {:.0f}, player at y {:.0f}",
                    100 * gate.right / layer->m_levelLength, gate.portals.size(), static_cast<int>(portal->getType()),
                    portal->getPositionY(), layer->m_player1->m_position.y);
            }
            return;
        }
    }

    // Item counters the player changed (blocks hit, items picked up) can open paths and coins later on. When the
    // coins depend on known counters only those count, and only up to what is needed, to keep the cells few.
    uint64_t itemsHash(GJBaseGameLayer* layer) {
        uint64_t sum = 0;
        auto add = [&](int id, int value) {
            if (value != 0) {
                uint64_t item = 0;
                mix(item, id);
                mix(item, value);
                sum += item;
            }
        };
        if (!s.graph.needs.empty() && !layer->m_isPlatformer) {
            for (auto const& need : s.graph.needs) {
                add(need.item, std::clamp(itemCount(layer, need.item), 0, need.count));
            }
        } else {
            for (auto [id, value] : layer->m_effectManager->m_itemCountMap) {
                add(id, value);
            }
        }
        return sum;
    }

    void mixGoals(uint64_t& key, GJBaseGameLayer* layer) {
        // Mixed in only when it applies, so that keys on other levels stay as they were.
        if (int way = heading(layer->m_player1); way != 1) {
            mix(key, way);
        }
        for (auto const& source : s.graph.sources) {
            if (source.coin >= 0 && !s.coinObjects[source.coin]->m_isGroupDisabled) {
                mix(key, source.coin + 1);
            }
        }
    }

}
