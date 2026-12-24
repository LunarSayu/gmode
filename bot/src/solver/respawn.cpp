#include "respawn.hpp"

#include <span>
#include <unordered_set>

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

        // GD resets every object of the level on a respawn, which takes milliseconds on big levels. Plain blocks and
        // hazards outside of any group never change during a run. Decoration does, but the search does not draw it
        // and nothing collides with it, so it can wait, unless triggers take their center or destination from it.
        // Now and then everything is reset, or moves replayed from checkpoints would carry it further and further away.
        constexpr int FULL_RESET_EVERY = 25;

        // The groups that triggers move other groups around or towards, and that teleports lead to.
        std::unordered_set<int> centerGroups(PlayLayer* layer) {
            std::unordered_set<int> groups;
            for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
                auto* effect = typeinfo_cast<EffectGameObject*>(object);
                if (!effect) {
                    continue;
                }
                groups.insert({effect->m_centerGroupID, effect->m_targetModCenterID, effect->m_rotationTargetID});
                // Area effects build on where they left an object, so what they move has to be put back every time.
                if (typeinfo_cast<TeleportPortalObject*>(object) || typeinfo_cast<EnterEffectObject*>(object)) {
                    groups.insert(effect->m_targetGroupID);
                }
                // A remap can turn any group into a center.
                if (auto* spawn = typeinfo_cast<SpawnTriggerGameObject*>(object)) {
                    for (auto const& remap : spawn->m_remapObjects) {
                        groups.insert({remap.m_groupID, remap.m_oldGroupID, remap.m_chance});
                    }
                }
            }
            groups.erase(0);
            return groups;
        }

        bool mattersToRuns(GameObject* object, std::unordered_set<int> const& centers) {
            std::span<short const> groups;
            if (object->m_groups) {
                groups = {object->m_groups->data(), static_cast<size_t>(object->m_groupCount)};
            }
            switch (object->getType()) {
                case GameObjectType::Solid:
                case GameObjectType::Hazard:
                case GameObjectType::Slope:
                    return !groups.empty() || typeid(*object) != typeid(GameObject);
                case GameObjectType::Decoration:
                    return typeinfo_cast<EffectGameObject*>(object) || object->m_hasGroupParentsString ||
                        std::ranges::any_of(groups, [&](int group) { return centers.contains(group); });
                default:
                    return true;
            }
        }

        void resetLevel(PlayLayer* layer, bool everything) {
            if (!s.changingObjects) {
                auto centers = centerGroups(layer);
                s.changingObjects = CCArray::create();
                for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
                    if (mattersToRuns(object, centers)) {
                        s.changingObjects->addObject(object);
                    }
                }
                log::info("solver: a respawn resets {} of {} objects", s.changingObjects->count(), layer->m_objects->count());
                // The level may have been played before the search.
                everything = true;
            }
            // An object draws a random number when it is reset, and area effects vary its moves by it. So the
            // numbers are drawn the way the playback draws them, and a partial reset keeps them.
            if (everything || s.attempts % FULL_RESET_EVERY == 0) {
                GameToolbox::fast_srand(macro::SEED);
                layer->resetLevel();
                return;
            }
            std::vector<short> variances;
            for (auto* object : CCArrayExt<GameObject*>(s.changingObjects)) {
                variances.push_back(object->m_varianceIndex);
            }
            auto* all = std::exchange(layer->m_objects, s.changingObjects.data());
            layer->resetLevel();
            layer->m_objects = all;
            for (size_t i = 0; auto* object : CCArrayExt<GameObject*>(s.changingObjects)) {
                object->m_varianceIndex = variances[i++];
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
        resetLevel(layer, true);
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
        resetLevel(layer, false);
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
