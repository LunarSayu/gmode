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

        // GD picks up coins and enters portals when a player's rect touches them.
        bool touches(PlayLayer* layer, GameObject* object) {
            auto rect = object->getObjectRect();
            return layer->m_player1->getObjectRect().intersectsRect(rect) ||
                (layer->m_gameState.m_isDualMode && layer->m_player2->getObjectRect().intersectsRect(rect));
        }

        bool isRoutePortal(GameObjectType type) {
            switch (type) {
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
                    return false;
            }
        }
    }

    int collectedCoins() {
        return std::min(static_cast<int>(s.pickedCoins.size()), MAX_COINS);
    }
    
    void findCoins(GJBaseGameLayer* layer) {
        s.coinObjects.clear();
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            auto type = object->getType();
            if (type == GameObjectType::SecretCoin || type == GameObjectType::UserCoin) {
                s.coinObjects.push_back(object);
            }
        }
    }

    // The level only scrolls forward: a run that leaves more coins behind than the level has to spare
    // can no longer collect all of them and counts as a death.
    void checkCoins(PlayLayer* layer) {
        float x = layer->m_player1->getObjectRect().getMinX();
        int missed = 0;
        for (auto* coin : s.coinObjects) {
            if (std::find(s.pickedCoins.begin(), s.pickedCoins.end(), coin) != s.pickedCoins.end()) {
                continue;
            }
            // Triggers move coins in and toggle them on and off: a coin counts only if touched while enabled.
            if (!coin->m_isGroupDisabled && touches(layer, coin)) {
                s.pickedCoins.push_back(coin);
            } else {
                missed += coin->getObjectRect().getMaxX() < x;
            }
        }
        if (missed > static_cast<int>(s.coinObjects.size()) - s.requiredCoins) {
            s.died = true;
            s.cause = "left a coin behind";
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
        GameObject* next = nullptr;
        for (auto* coin : s.coinObjects) {
            bool missing = std::find(cell.coins.begin(), cell.coins.end(), coin) == cell.coins.end();
            if (missing && coin->getRealPosition().x > cell.position.x && (!next || coin->getRealPosition().x < next->getRealPosition().x)) {
                next = coin;
            }
        }
        if (!next || next->getRealPosition().x - cell.position.x > COIN_LOOKAHEAD) {
            return 1;
        }
        return 1 + COIN_PULL * std::exp(-std::abs(next->getRealPosition().y - cell.position.y) / COIN_HEIGHT);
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

    void findGates(PlayLayer* layer) {
        std::vector<GameObject*> portals;
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            if (isRoutePortal(object->getType())) {
                portals.push_back(object);
            }
        }
        std::ranges::sort(portals, {}, [](GameObject* portal) { return portal->getObjectRect().getMinX(); });
        s.gates.clear();
        float start = layer->m_player1->getObjectRect().getMaxX();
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
        float x = layer->m_player1->getObjectRect().getMinX();
        for (size_t i = s.nextGate; i-- > 0 && !s.gates[i].proven;) {
            s.gates[i].proven = !s.gates[i].dropped && x > s.gates[i].right + GATE_PROOF;
        }
        while (s.nextGate < s.gates.size()) {
            auto& gate = s.gates[s.nextGate];
            if (gate.dropped || std::ranges::any_of(gate.portals, [&](GameObject* portal) { return touches(layer, portal); })) {
                ++s.nextGate;
                continue;
            }
            if (x <= gate.right) {
                return;
            }
            s.died = true;
            s.cause = fmt::format("missed portal gate at x {:.0f} ({} portals, first id {} at y {:.0f})", gate.right,
                gate.portals.size(), gate.portals.front()->m_objectID, gate.portals.front()->getPositionY());
            if (!gate.proven && ++gate.misses >= GATE_PATIENCE) {
                gate.dropped = true;
                auto* portal = gate.portals.front();
                log::info("solver: dropped the portal gate at {:.0f}%: {} portals, type {} at y {:.0f}, player at y {:.0f}",
                    100 * gate.right / layer->m_levelLength, gate.portals.size(), static_cast<int>(portal->getType()),
                    portal->getPositionY(), layer->m_player1->m_position.y);
            }
            return;
        }
    }

    // Item counters the player changed (blocks hit, items picked up) can open paths and coins later on.
    uint64_t itemsHash(GJBaseGameLayer* layer) {
        uint64_t sum = 0;
        for (auto [id, value] : layer->m_effectManager->m_itemCountMap) {
            if (value != 0) {
                uint64_t item = 0;
                mix(item, id);
                mix(item, value);
                sum += item;
            }
        }
        return sum;
    }
}
