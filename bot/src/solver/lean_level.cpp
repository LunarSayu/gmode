#include "lean_level.hpp"

#include <span>
#include <unordered_set>

using namespace geode::prelude;

namespace solver::detail {
    namespace {
        std::span<short const> groupsOf(GameObject* object) {
            return object->m_groups ? std::span<short const>(object->m_groups->data(), object->m_groupCount)
                                    : std::span<short const>();
        }

        // Whether a trigger only does the same thing to each object of its target group. Others pick one object out of the
        // group, at random or because it is the only one, or draw a random number for each.
        bool treatsTargetsAlike(EffectGameObject* trigger) {
            switch (trigger->m_objectID) {
                case 901: // move
                case 1346: // rotate
                    return !trigger->m_useMoveTarget && !trigger->m_isDirectionFollowSnap360 && !trigger->m_isDynamicMode;
                case 1006: // pulse
                case 1007: // alpha
                case 1049: // toggle
                case 1268: // spawn
                case 1347: // follow
                case 1616: // stop
                case 1814: // follow player y
                case 2067: // scale
                case 3032: // keyframe
                case 3033: // keyframe animation
                    return true;
                default:
                    return typeinfo_cast<EnterEffectObject*>(trigger) != nullptr;
            }
        }

        // The groups that have to stay whole: those that triggers move others around or towards, that teleports lead to,
        // or whose objects a trigger does not treat alike.
        std::unordered_set<int> wholeGroups(PlayLayer* layer) {
            std::unordered_set<int> groups;
            for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
                auto* effect = typeinfo_cast<EffectGameObject*>(object);
                if (!effect) {
                    continue;
                }
                groups.insert({effect->m_centerGroupID, effect->m_targetModCenterID, effect->m_rotationTargetID});
                if (!treatsTargetsAlike(effect)) {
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

        // Area effects keep lists of their own for groups with parents or linked objects.
        std::unordered_set<GameObject*> areaObjects(PlayLayer* layer) {
            std::unordered_set<GameObject*> objects;
            auto addAll = [&](CCObject* list) {
                if (auto* array = typeinfo_cast<CCArray*>(list)) {
                    for (auto* object : CCArrayExt<GameObject*>(array)) {
                        objects.insert(object);
                    }
                }
            };
            for (auto* list : CCArrayExt<CCObject*>(layer->m_targetGroupsArray)) {
                addAll(list);
                if (auto* byParent = typeinfo_cast<CCDictionary*>(list)) {
                    for (auto [parent, children] : CCDictionaryExt<int, CCObject*>(byParent)) {
                        addAll(children);
                    }
                }
            }
            return objects;
        }

        bool mattersToRuns(GameObject* object, std::unordered_set<int> const& whole, std::unordered_set<GameObject*> const& area) {
            auto groups = groupsOf(object);
            switch (object->getType()) {
                case GameObjectType::Solid:
                case GameObjectType::Hazard:
                case GameObjectType::Slope:
                    return !groups.empty() || typeid(*object) != typeid(GameObject);
                case GameObjectType::Decoration:
                    return !groups.empty() && (typeinfo_cast<EffectGameObject*>(object) || object->m_hasGroupParentsString ||
                        area.contains(object) || std::ranges::any_of(groups, [&](int group) { return whole.contains(group); }));
                default:
                    return true;
            }
        }

        // Whether resetting a plain object would change anything a run depends on. It also puts back what only drawing
        // uses. An activated object is one on the screen; the reset takes it off when the screen is elsewhere.
        // Toggled groups are not looked at here.
        bool plainChanged(GameObject const* object) {
            return object->m_isActivated || object->m_isDisabled || object->m_isDisabled2 ||
                object->m_positionX != object->m_startPosition.x || object->m_positionY != object->m_startPosition.y ||
                object->m_lastPosition.x != object->m_startPosition.x || object->m_lastPosition.y != object->m_startPosition.y ||
                object->m_positionXOffset != 0 || object->m_positionYOffset != 0 ||
                object->m_rotationXOffset != 0 || object->m_rotationYOffset != 0 ||
                object->m_scaleXOffset != 0 || object->m_scaleYOffset != 0 ||
                // The part of the offsets above that comes from area effects, and the step they were last applied in.
                object->m_unk2A8 != 0 || object->m_unk2B0 != 0 || object->m_unk2BC != 0 || object->m_unk2C0 != 0 ||
                object->m_unk4C8 != -1 ||
                object->m_scaleX != object->m_startScaleX || object->m_scaleY != object->m_startScaleY ||
                object->m_fRotationX != object->m_startRotationX || object->m_fRotationY != object->m_startRotationY;
        }

        // The same for triggers and other objects that can be activated.
        bool enhancedChanged(GameObject const* plain) {
            auto const* object = static_cast<EnhancedGameObject const*>(plain);
            return plainChanged(plain) || object->m_activated || object->m_activatedByPlayer1 ||
                object->m_activatedByPlayer2 || object->m_poweredOn || object->m_state != 0 || object->m_animateOnTrigger ||
                // The steps in which its position was last saved, and in which it was last moved, rotated or scaled.
                object->m_unk4C0 != -1 || object->m_unk4C4 != -1 || object->m_unk4CC != -1;
        }

        // Picks the check for an object. The classes that reset more than the two above are always reset.
        bool (*changeCheck(GameObject* object))(GameObject const*) {
            if (typeinfo_cast<RingObject*>(object) || typeinfo_cast<AnimatedGameObject*>(object) ||
                typeinfo_cast<SpecialAnimGameObject*>(object) || typeinfo_cast<ParticleGameObject*>(object) ||
                typeinfo_cast<LabelGameObject*>(object) || typeinfo_cast<SequenceTriggerGameObject*>(object) ||
                typeinfo_cast<CheckpointGameObject*>(object)) {
                return [](GameObject const*) { return true; };
            }
            return typeinfo_cast<EnhancedGameObject*>(object) ? enhancedChanged : plainChanged;
        }
    }

    LeanLevel::LeanLevel(PlayLayer* layer) : m_layer(layer) {
        auto whole = wholeGroups(layer);
        auto area = areaObjects(layer);
        std::unordered_set<GameObject*> needed;
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            if (mattersToRuns(object, whole, area)) {
                needed.insert(object);
                m_objects.push_back({object, changeCheck(object)});
            }
        }
        for (auto* groups : {&layer->m_groups, &layer->m_staticGroups, &layer->m_optimizedGroups}) {
            for (size_t id = 1; id < groups->size(); ++id) {
                auto* group = (*groups)[id];
                if (!group || whole.contains(static_cast<int>(id))) {
                    continue;
                }
                auto* lean = CCArray::create();
                for (auto* object : CCArrayExt<GameObject*>(group)) {
                    if (needed.contains(object)) {
                        lean->addObject(object);
                    }
                }
                if (lean->count() < group->count()) {
                    m_groups.push_back({group, lean});
                }
            }
        }
        std::ranges::copy_if(layer->m_dynamicSaveObjects, std::back_inserter(m_dynamicSaveObjects),
            [&](GameObject* object) { return needed.contains(object); });
        swapContents();
        log::info("solver: runs depend on {} of {} objects, {} groups are leaner", m_objects.size(), layer->m_objects->count(),
            m_groups.size());
    }

    LeanLevel::~LeanLevel() {
        swapContents();
    }

    void LeanLevel::swapContents() {
        for (auto& [group, other] : m_groups) {
            std::swap(group->data, other->data);
        }
        std::swap(m_layer->m_dynamicSaveObjects, m_dynamicSaveObjects);
    }

    void LeanLevel::respawn() {
        auto* changed = CCArray::create();
        // Resetting an object draws a new random variance for it, which area effects apply to its moves. The playback
        // does that only once, at the start.
        std::vector<short> variances;
        for (auto [object, isChanged] : m_objects) {
            // A checkpoint toggles thousands of objects that differ in nothing else, so this is put back right here.
            if (object->m_enabledGroupsCounter != 0) {
                object->m_enabledGroupsCounter = 0;
                object->m_isGroupDisabled = false;
            }
            if (isChanged(object)) {
                changed->addObject(object);
                variances.push_back(object->m_varianceIndex);
            }
        }
        auto* all = std::exchange(m_layer->m_objects, changed);
        m_layer->resetLevel();
        m_layer->m_objects = all;
        for (size_t i = 0; auto* object : CCArrayExt<GameObject*>(changed)) {
            object->m_varianceIndex = variances[i++];
        }
    }
}
