#include "classic.hpp"
#include "goals.hpp"
#include "respawn.hpp"

#include <cmath>

using namespace geode::prelude;

namespace solver::detail {
    namespace {
        constexpr size_t CELL_DECISIONS = 8;
        constexpr float CELL_HEIGHT = 15;
        constexpr double RISING = 1;
        // An exploration that finds no new cell for this many decisions is abandoned.
        constexpr size_t IDLE_LIMIT = 60;
        // A cell this many decisions behind the furthest one is e times less likely to be picked.
        constexpr double PICK_FALLOFF = 60;
        // After STUCK_PATIENCE attempts without getting further, each kind of player state (game mode, size,
        // gravity, dual) reached within STUCK_HORIZON decisions of the furthest point gets its own frontier:
        // the way on may need another portal taken earlier.
        constexpr int STUCK_PATIENCE = 2000;
        constexpr size_t STUCK_HORIZON = 2000;
        // A cell this far behind its frontier is practically never picked again. Its checkpoint (half a megabyte
        // on big levels) is freed unless the cell lies on the way to a cell still in play, which polishing replays.
        constexpr size_t FORGET_BEHIND = STUCK_HORIZON + 10 * static_cast<size_t>(PICK_FALLOFF);
        constexpr size_t FORGET_STEP = 250;
        // With coins on, each collected coin makes a cell this many times more likely to be picked.
        constexpr double COIN_BONUS = 10;
        // Likewise for each step of the item counters the coins need.
        constexpr double ITEM_BONUS = 3;

        int kindOf(PlayLayer* layer, PlayerObject* p) {
            int kind = layer->m_gameState.m_isDualMode;
            for (bool flag : {p->m_isShip, p->m_isBird, p->m_isBall, p->m_isDart, p->m_isRobot, p->m_isSpider,
                              p->m_isSwing, p->m_isUpsideDown, p->m_vehicleSize < 1}) {
                kind = kind << 1 | flag;
            }
            return kind;
        }

        uint64_t cellKey(PlayLayer* layer, size_t decision, int coins) {
            uint64_t key = 0;
            mix(key, decision / CELL_DECISIONS);
            mix(key, coins);
            mix(key, s.held);
            mix(key, static_cast<int64_t>(itemsHash(layer)));
            for (auto* p : {layer->m_player1, layer->m_player2}) {
                mix(key, static_cast<int64_t>(std::floor(p->m_position.y / CELL_HEIGHT)));
                mix(key, kindOf(layer, p));
                // Rising and falling at the same height lead to different places: a jump over a spike to an orb
                // needs the rising one, and the cell keeps whichever came first.
                mix(key, (p->m_yVelocity > RISING) - (p->m_yVelocity < -RISING));
            }
            mixGoals(key, layer);
            return key;
        }

        // Prefers cells near the furthest point, with more coins, and fresh over ones that keep dying.
        Cell* pick() {
            bool stuck = s.attempts - s.advancedAt > STUCK_PATIENCE;
            std::vector<Cell*> options;
            std::vector<double> weights;
            for (auto& [key, cell] : s.cells) {
                if (!cell.checkpoint) {
                    continue;
                }
                size_t front = s.furthest[cell.coinCount()];
                if (size_t kindFront = s.kindFurthest[cell.kind * (MAX_COINS + 1) + cell.coinCount()];
                    stuck && kindFront + STUCK_HORIZON >= front) {
                    front = kindFront;
                }
                double behind = static_cast<double>(front - s.nodes[cell.node].decision);
                double weight = std::exp(-behind / PICK_FALLOFF) * std::pow(COIN_BONUS, cell.coinCount()) *
                    std::pow(ITEM_BONUS, cell.items) / (1 + cell.visits);
                options.push_back(&cell);
                weights.push_back(s.coins ? weight * coinPull(cell) : weight);
            }
            std::discrete_distribution<size_t> distribution(weights.begin(), weights.end());
            return options[distribution(s.random)];
        }

        void forgetOldCells() {
            std::vector<bool> keep(s.nodes.size());
            for (auto& [key, cell] : s.cells) {
                if (!cell.checkpoint || s.nodes[cell.node].decision + FORGET_BEHIND < s.furthest[cell.coinCount()]) {
                    continue;
                }
                for (int n = cell.node; n >= 0 && !keep[n]; n = s.nodes[n].parent) {
                    keep[n] = true;
                }
            }
            for (auto& [key, cell] : s.cells) {
                if (cell.checkpoint && !keep[cell.node]) {
                    cell.checkpoint->release();
                    cell.checkpoint = nullptr;
                }
            }
        }
    
        // Cells are taken while holding too, so long holds (dash orbs) can be found in pieces.
        void addCell(PlayLayer* layer, uint64_t key, size_t k, int coins) {
            auto* checkpoint = layer->createCheckpoint();
            checkpoint->retain();
            s.nodes.push_back({s.parent, k, layer->m_gameState.m_currentProgress, key, std::move(s.inputs)});
            s.parent = static_cast<int>(s.nodes.size() - 1);
            s.base = k;
            s.inputs.clear();
            s.idle = 0;
            if (k > s.furthest[coins]) {
                s.furthest[coins] = k;
                s.advancedAt = s.attempts;
            }
            int kind = kindOf(layer, layer->m_player1);
            auto& kindFront = s.kindFurthest[kind * (MAX_COINS + 1) + coins];
            kindFront = std::max(kindFront, k);
            auto& cell = s.cells.emplace(key, Cell{s.parent, checkpoint, GameToolbox::getfast_srand(),
                practice_fix::capture(layer->m_player1), practice_fix::capture(layer->m_player2), s.pickedCoins, kind,
                s.held, s.nextGate, layer->m_player1->m_position}).first->second;
            cell.items = itemScore(layer);
            cell.heading = heading(layer->m_player1);
            if (k >= s.forgottenAt + FORGET_STEP) {
                s.forgottenAt = k;
                forgetOldCells();
            }
        }
    }

    void restart(PlayLayer* layer) {
        if (s.cells.empty()) {
            restartFromStart(layer);
            return;
        }
        auto* cell = pick();
        ++cell->visits;
        respawnAt(layer, *cell);
    }

    bool atBoundary(PlayLayer* layer) {
        size_t k = decisionAt(layer);
        if (k == s.lastDecision) {
            return true;
        }
        s.lastDecision = k;
        if (k > s.base) {
            int coins = s.coins ? collectedCoins() : 0;
            auto key = cellKey(layer, k, coins);
            if (!s.cells.contains(key) && !outsideLevel(layer)) {
                addCell(layer, key, k, coins);
            } else if (++s.idle > IDLE_LIMIT) {
                restart(layer);
                return false;
            }
        }
        if (std::bernoulli_distribution(s.want & buttons::JUMP ? s.releaseChance : s.pressChance)(s.random)) {
            s.want ^= buttons::JUMP;
        }
        // Two-player levels give each half of the dual its own button.
        if (layer->m_levelSettings->m_twoPlayerMode) {
            if (!layer->m_gameState.m_isDualMode) {
                s.want &= ~buttons::JUMP2;
            } else if (std::bernoulli_distribution(s.want & buttons::JUMP2 ? s.releaseChance : s.pressChance)(s.random)) {
                s.want ^= buttons::JUMP2;
            }
        }
        return true;
    }
}
