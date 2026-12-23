#include "respawn.hpp"

using namespace geode::prelude;

namespace solver::detail {
    namespace {
        // Each exploration gets its own chances per decision to press and to release, picked from these:
        // a quick press with a rare release holds through dash orbs and long ship climbs, frequent
        // switches spam waves.
        constexpr std::array<double, 4> SWITCH_CHANCES{0.01, 0.03, 0.1, 0.3};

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
            ++s.attempts;
        }

        // GD resets every object of the level on a respawn, which takes milliseconds on big levels. Plain blocks,
        // hazards and decoration outside of any group never change during a run, so they are left out.
        bool changesDuringRun(GameObject* object) {
            switch (object->getType()) {
                case GameObjectType::Solid:
                case GameObjectType::Hazard:
                case GameObjectType::Slope:
                case GameObjectType::Decoration:
                    return object->m_groupCount > 0 || typeid(*object) != typeid(GameObject);
                default:
                    return true;
            }
        }

        void resetLevel(PlayLayer* layer) {
            if (!s.changingObjects) {
                s.changingObjects = CCArray::create();
                for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
                    if (changesDuringRun(object)) {
                        s.changingObjects->addObject(object);
                    }
                }
                log::info("solver: a respawn resets {} of {} objects", s.changingObjects->count(), layer->m_objects->count());
                // The level may have been played before the search: once everything has to be put back.
                layer->resetLevel();
                return;
            }
            // The check from the start runs under the conditions of the playback, which resets everything.
            if (s.phase == Phase::Verify) {
                layer->resetLevel();
                return;
            }
            auto* all = std::exchange(layer->m_objects, s.changingObjects.data());
            layer->resetLevel();
            layer->m_objects = all;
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
        GameToolbox::fast_srand(macro::SEED);
        resetLevel(layer);
        beginExploration(-1, 0);
        s.pickedCoins.clear();
        s.nextGate = 0;
    }

    void respawnAt(PlayLayer* layer, Cell const& cell) {
        setHeld(layer, 0);
        // The checkpoint array stays empty except during the respawn: storeCheckpoint and
        // removeCheckpoint expect it in creation order and crash otherwise.
        auto* array = layer->m_checkpointArray;
        array->addObject(cell.checkpoint);
        resetLevel(layer);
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
                cell.checkpoint->release();
            }
        }
        s.cells.clear();
        s.changingObjects = nullptr;
    }
}
