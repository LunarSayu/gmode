#include "classic.hpp"
#include "goals.hpp"
#include "respawn.hpp"
#include "../memory.hpp"

#include <cmath>
#include <span>

using namespace geode::prelude;

namespace solver::detail {
    namespace {
        // After STUCK_PATIENCE attempts without getting further, each kind of player state (game mode, size,
        // gravity, dual) reached within STUCK_HORIZON decisions of the furthest point gets its own frontier:
        // the way on may need another portal taken earlier.
        constexpr int STUCK_PATIENCE = 2000;
        constexpr size_t STUCK_HORIZON = 2000;
        // A cell this far behind its frontier is practically never picked again. Its checkpoint (half a megabyte
        // on big levels) is freed unless the cell lies on the way to a cell still in play, which polishing replays.
        constexpr size_t FORGET_BEHIND = STUCK_HORIZON + 10 * static_cast<size_t>(classic::PICK_FALLOFF);
        constexpr size_t FORGET_STEP = 250;
        // With coins on, each collected coin makes a cell this many times more likely to be picked.
        constexpr double COIN_BONUS = 10;
        // Likewise for each step of the item counters the coins need.
        constexpr double ITEM_BONUS = 3;
        constexpr int LOG_EVERY = 500;
        // The checkpoints of a long search took 11 GB on a huge level, where each grows to 2 MB towards the end. The game
        // may take this part of the memory, and is to leave this much to the rest of the computer.
        constexpr size_t MEMORY_SHARE = 4;
        constexpr size_t MEMORY_LEFT = size_t{3} << 30;
        // Dropping checkpoints does not give all of their memory back. It has to grow this much before the next time.
        constexpr size_t MEMORY_GROWTH = size_t{512} << 20;
        // Checked every so many cells.
        constexpr size_t MEMORY_STEP = 100;

        int kindOf(PlayLayer* layer, PlayerObject* p) {
            int kind = layer->m_gameState.m_isDualMode;
            for (bool flag : {p->m_isShip, p->m_isBird, p->m_isBall, p->m_isDart, p->m_isRobot, p->m_isSpider,
                              p->m_isSwing, p->m_isUpsideDown, p->m_vehicleSize < 1}) {
                kind = kind << 1 | flag;
            }
            return kind;
        }

        classic::Flight flight(PlayerObject* p) {
            auto control = p->m_isSideways ? classic::Control::None
                : p->m_isShip || p->m_isDart ? classic::Control::Hold
                : p->m_isBird || p->m_isSwing ? classic::Control::Tap
                                              : classic::Control::None;
            return {p->m_position.y, control, p->m_isUpsideDown};
        }

        uint64_t cellKey(PlayLayer* layer, size_t decision, int coins) {
            uint64_t key = 0;
            mix(key, decision / classic::CELL_DECISIONS);
            mix(key, coins);
            mix(key, s.held);
            mix(key, static_cast<int64_t>(itemsHash(layer)));
            for (auto* p : {layer->m_player1, layer->m_player2}) {
                classic::mixBody(key, p->m_position.y, p->m_yVelocity, kindOf(layer, p));
            }
            mixGoals(key, layer);
            return key;
        }

        size_t behindFront(Cell const& cell) {
            return s.furthest[cell.coinCount()] - s.nodes[cell.node].decision;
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
                double weight = classic::pickWeight(behind, cell.visits) * std::pow(COIN_BONUS, cell.coinCount()) *
                    std::pow(ITEM_BONUS, cell.items);
                options.push_back(&cell);
                weights.push_back(s.coins ? weight * coinPull(cell) : weight);
            }
            std::discrete_distribution<size_t> distribution(weights.begin(), weights.end());
            return options[distribution(s.random)];
        }

        void releaseCheckpoint(Cell& cell) {
            cell.checkpoint->release();
            cell.checkpoint = nullptr;
            s.fineCells -= cell.fine;
        }

        void forgetOldCells() {
            std::vector<int> inPlay;
            for (auto const& [key, cell] : s.cells) {
                if (cell.checkpoint && s.nodes[cell.node].decision + FORGET_BEHIND >= s.furthest[cell.coinCount()]) {
                    inPlay.push_back(cell.node);
                }
            }
            auto keep = classic::withAncestors(s.nodes, inPlay);
            for (auto& [key, cell] : s.cells) {
                if (cell.checkpoint && !keep[cell.node]) {
                    releaseCheckpoint(cell);
                }
            }
        }

        void forgetFineCells() {
            std::vector<Cell*> fine;
            for (auto& [key, cell] : s.cells) {
                if (!cell.checkpoint || !cell.fine) {
                    continue;
                }
                if (behindFront(cell) > classic::FINE_KEEP) {
                    releaseCheckpoint(cell);
                } else {
                    fine.push_back(&cell);
                }
            }
            if (fine.size() >= classic::FINE_LIMIT) {
                auto half = fine.begin() + static_cast<ptrdiff_t>(fine.size() / 2);
                std::ranges::nth_element(fine, half, {}, [](Cell const* cell) {
                    return classic::pickWeight(static_cast<double>(behindFront(*cell)), cell->visits);
                });
                std::for_each(fine.begin(), half, [](Cell* cell) { releaseCheckpoint(*cell); });
            }
        }

        // Drops the half of the checkpoints least likely to be picked.
        void saveMemory() {
            if (memory::used() < std::max(memory::allowance(MEMORY_SHARE, MEMORY_LEFT), s.memoryLimit)) {
                return;
            }
            std::vector<Cell*> held;
            for (auto& [key, cell] : s.cells) {
                if (cell.checkpoint) {
                    held.push_back(&cell);
                }
            }
            auto half = held.begin() + static_cast<ptrdiff_t>(held.size() / 2);
            std::ranges::nth_element(held, half, {}, [](Cell const* cell) {
                return classic::pickWeight(static_cast<double>(behindFront(*cell)), cell->visits);
            });
            size_t dropped = 0;
            for (auto* cell : std::span(held.begin(), half)) {
                if (!classic::isMilestone(s.nodes, cell->node)) {
                    releaseCheckpoint(*cell);
                    ++dropped;
                }
            }
            s.memoryLimit = memory::used() + MEMORY_GROWTH;
            log::info("solver: {} MB in use, dropped {} of {} checkpoints", memory::used() >> 20, dropped, held.size());
        }

        // Cells are taken while holding too, so long holds (dash orbs) can be found in pieces.
        void addCell(PlayLayer* layer, uint64_t key, size_t k, int coins, bool fine) {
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
            cell.fine = fine;
            s.fineCells += fine;
            if (s.fineCells >= classic::FINE_LIMIT || (s.fineCells > 0 && k >= s.fineForgottenAt + classic::FINE_FORGET_STEP)) {
                s.fineForgottenAt = k;
                forgetFineCells();
            }
            if (k >= s.forgottenAt + FORGET_STEP) {
                s.forgottenAt = k;
                forgetOldCells();
            }
            if (s.cells.size() % MEMORY_STEP == 0) {
                saveMemory();
            }
        }

        // The furthest decision with the most coins any run has collected.
        size_t front() {
            auto reached = std::ranges::find_if(s.furthest.rbegin(), s.furthest.rend(), [](size_t k) { return k > 0; });
            return reached == s.furthest.rend() ? 0 : *reached;
        }

        void logProgress() {
            std::string ways;
            for (auto const& [name, counts] : s.ways) {
                ways += fmt::format(", {} {} of {}", name, counts[1], counts[0]);
            }
            log::info("solver: attempt {}, {} ticks, front at decision {} (best {}%), deepest death {}, no progress for {} attempts, "
                "careful {}, {} cells, {} fine ones held, {} deep runs, {} retries diverged; attempts that moved the front{}",
                s.attempts, s.ticks, front(), s.best, s.deepRuns.deepestDecision(), s.attempts - s.advancedAt, s.careful,
                s.cells.size(), s.fineCells, s.deepRuns.size(), s.divergedRetries, ways);
        }

        // Takes stock of the exploration that just ended.
        void concludeRun(PlayLayer* layer) {
            auto& counts = s.ways[s.way];
            ++counts[0];
            counts[1] += s.advancedAt == s.attempts;
            if (s.died) {
                // The script was survived once, so a death on the way means that the respawn lost something.
                s.divergedRetries += s.retry && s.retry->way != classic::Way::Vary && s.lastDecision * DECISION < s.retry->until;
                // A run that left the level lives on in the void; it is no way forward.
                if (!outsideLevel(layer)) {
                    s.deepRuns.add(s.parent, s.lastDecision, s.coins ? collectedCoins() : 0, std::move(s.inputs), s.attempts);
                }
            }
            if (s.attempts % LOG_EVERY == 0) {
                logProgress();
            }
        }
    }

    void restart(PlayLayer* layer) {
        concludeRun(layer);
        s.retry.reset();
        s.steering.reset();
        s.nextScripted = 0;
        s.way = "plain";
        if (s.cells.empty()) {
            restartFromStart(layer);
            return;
        }
        s.careful = s.stall.careful(s.attempts - s.advancedAt, front());
        if (s.careful && std::bernoulli_distribution(classic::RETRY_CHANCE)(s.random)) {
            s.retry = s.deepRuns.retry(s.nodes, [](int node) { return s.cells.at(s.nodes[node].cell).checkpoint != nullptr; },
                s.attempts, s.random);
        }
        auto& cell = s.retry ? s.cells.at(s.nodes[s.retry->node].cell) : *pick();
        ++cell.visits;
        respawnAt(layer, cell);
        bool steer = s.retry ? s.retry->way == classic::Way::Steer
                             : s.careful && std::bernoulli_distribution(classic::STEER_CHANCE)(s.random);
        if (steer) {
            s.steering.emplace(layer->m_player1->m_position.y, s.random);
        }
        if (s.retry) {
            s.way = fmt::format("{} retry", classic::WAY_NAMES[static_cast<size_t>(s.retry->way)]);
        } else if (s.careful) {
            s.way = steer ? "careful steered" : "careful random";
        }
    }

    bool atBoundary(PlayLayer* layer) {
        size_t k = decisionAt(layer);
        if (k == s.lastDecision) {
            return true;
        }
        s.lastDecision = k;
        auto flying = flight(layer->m_player1);
        if (k > s.base) {
            int coins = s.coins ? collectedCoins() : 0;
            auto key = cellKey(layer, k, coins);
            bool fine = s.careful && flying.control != classic::Control::None && k + classic::FINE_STRETCH > s.furthest[coins] &&
                s.cells.contains(key);
            if (fine) {
                classic::mixFine(key, layer->m_player1->m_position.y, layer->m_player1->m_yVelocity);
            }
            if (!s.cells.contains(key) && !outsideLevel(layer)) {
                addCell(layer, key, k, coins, fine);
            } else if ((!s.retry || k > s.retry->end) && ++s.idle > classic::IDLE_LIMIT) {
                restart(layer);
                return false;
            }
        }
        if (unsigned frame = layer->m_gameState.m_currentProgress; s.retry && frame < s.retry->until) {
            for (auto const& script = s.retry->script; s.nextScripted < script.size() && script[s.nextScripted].frame <= frame;) {
                s.want = macro::applyInput(s.want, script[s.nextScripted++]);
            }
            return true;
        }
        if (s.steering && flying.control != classic::Control::None) {
            bool hold = s.steering->hold(flying, s.want & buttons::JUMP, s.random);
            s.want = hold ? s.want | buttons::JUMP : s.want & ~buttons::JUMP;
        } else if (std::bernoulli_distribution(s.want & buttons::JUMP ? s.releaseChance : s.pressChance)(s.random)) {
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
