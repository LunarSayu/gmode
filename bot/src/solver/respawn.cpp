#include "respawn.hpp"

using namespace geode::prelude;

namespace solver::detail {
    namespace {
        // Each exploration gets its own chances per decision to press and to release, picked from these:
        // a quick press with a rare release holds through dash orbs and long ship climbs, frequent
        // switches spam waves.
        constexpr std::array<double, 4> SWITCH_CHANCES{0.01, 0.03, 0.1, 0.3};

        std::vector<CheckpointObject*> unused;

        void beginExploration(int parent, size_t base) {
            s.parent = parent;
            s.base = base;
            s.inputs.clear();
            s.idle = 0;
            s.want = 0;
            std::uniform_int_distribution<size_t> chance(0, SWITCH_CHANCES.size() - 1);
            s.pressChance = SWITCH_CHANCES[chance(s.random)];
            s.releaseChance = SWITCH_CHANCES[chance(s.random)];
            s.died = false;
            s.cause.clear();
            s.finished = false;
            s.lastDecision = SIZE_MAX;
            s.startedAt = s.level->m_gameState.m_currentProgress;
            ++s.attempts;
        }

        // Resets every object as the playback does. The check from the start needs the decoration too: it runs under the
        // conditions of the playback.
        void resetEverything(PlayLayer* layer) {
            if (s.phase == Phase::Verify) {
                s.lean = nullptr;
            }
            layer->resetLevel();
            if (!s.lean && s.phase != Phase::Verify) {
                s.lean = std::make_unique<LeanLevel>(layer);
            }
        }
    }

    void setHeld(GJBaseGameLayer* layer, buttons::Mask held) {
        s.injecting = true;
        for (auto const& button : buttons::ALL) {
            if ((held ^ s.held) & button.bit) {
                layer->handleButton((held & button.bit) != 0, button.id, !button.player2);
            }
        }
        s.injecting = false;
        s.held = held;
    }

    void restartFromStart(PlayLayer* layer) {
        setHeld(layer, 0);
        resetEverything(layer);
        beginExploration(-1, 0);
        s.pickedCoins.clear();
        s.nextGate = 0;
    }

    void respawnAt(PlayLayer* layer, Cell const& cell) {
        setHeld(layer, 0);
        if (!s.lean) {
            resetEverything(layer);
        }
        // The checkpoint array stays empty except during the respawn: storeCheckpoint and
        // removeCheckpoint expect it in creation order and crash otherwise.
        auto* array = layer->m_checkpointArray;
        array->addObject(cell.checkpoint);
        s.lean->respawn();
        array->removeObject(cell.checkpoint);
        GameToolbox::fast_srand(cell.rng);
        practice_fix::apply(layer->m_player1, cell.player1);
        practice_fix::apply(layer->m_player2, cell.player2);
        beginExploration(cell.node, s.nodes[cell.node].decision);
        // The snapshot already holds the button in PlayerObject; pressing again would be a new click,
        // and the release queued before the respawn must not reach the restored player.
        layer->m_queuedButtons.clear();
        s.held = s.want = cell.held;
        s.pickedCoins = cell.coins;
        s.nextGate = cell.nextGate;
    }

    void releaseCells() {
        for (auto& [key, cell] : s.cells) {
            if (cell.checkpoint) {
                unused.push_back(cell.checkpoint);
            }
        }
        s.cells.clear();
        s.lean = nullptr;
    }

    void freeCheckpoints(Clock::duration time) {
        for (auto started = Clock::now(); !unused.empty() && Clock::now() - started < time; unused.pop_back()) {
            unused.back()->release();
        }
    }
}
