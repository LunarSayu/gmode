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

        struct GroupUses {
            // Every object counts.
            std::unordered_set<int> whole;
            // Only the main object counts, which others turn around or follow: the group parent, or the only object.
            std::unordered_set<int> centers;
        };

        GroupUses groupUses(PlayLayer* layer) {
            GroupUses uses;
            for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
                auto* effect = typeinfo_cast<EffectGameObject*>(object);
                if (!effect) {
                    continue;
                }
                if (treatsTargetsAlike(effect)) {
                    uses.centers.insert(effect->m_centerGroupID);
                } else {
                    uses.whole.insert({effect->m_targetGroupID, effect->m_centerGroupID, effect->m_targetModCenterID,
                        effect->m_rotationTargetID});
                    if (auto* rotate = typeinfo_cast<EnhancedTriggerObject*>(object)) {
                        uses.whole.insert({rotate->m_minXID, rotate->m_minYID, rotate->m_maxXID, rotate->m_maxYID});
                    }
                }
                // A remap can turn any group into any other.
                if (auto* spawn = typeinfo_cast<SpawnTriggerGameObject*>(object)) {
                    for (auto const& remap : spawn->m_remapObjects) {
                        uses.whole.insert({remap.m_groupID, remap.m_oldGroupID, remap.m_chance});
                    }
                }
            }
            return uses;
        }

        // Adds what is missing for the centers to stay what they are. If several objects of a group shrank to one, that
        // one would become its main object, so there a second one stays.
        void addCenters(PlayLayer* layer, GroupUses const& uses, std::unordered_set<GameObject*>& needed) {
            auto isNeeded = [&](GameObject* object) { return needed.contains(object); };
            for (bool added = true; added;) {
                added = false;
                for (int id : uses.centers) {
                    auto* group = id > 0 && !uses.whole.contains(id) ? layer->getGroup(id) : nullptr;
                    if (!group) {
                        continue;
                    }
                    CCArrayExt<GameObject*> objects(group);
                    if (std::ranges::count_if(objects, isNeeded) == (objects.size() == 1 ? 0 : 1)) {
                        needed.insert(*std::ranges::find_if_not(objects, isNeeded));
                        added = true;
                    }
                }
            }
        }

        // Area effects keep four lists of their own for a group with parents or linked objects: the single objects, the
        // parents, and by parent what follows it. Returns all but the single objects.
        std::unordered_set<GameObject*> linkedObjects(PlayLayer* layer) {
            std::unordered_set<GameObject*> objects;
            auto addAll = [&](CCObject* list) {
                if (auto* array = typeinfo_cast<CCArray*>(list)) {
                    for (auto* object : CCArrayExt<GameObject*>(array)) {
                        objects.insert(object);
                    }
                }
            };
            for (size_t i = 0; auto* list : CCArrayExt<CCObject*>(layer->m_targetGroupsArray)) {
                if (i++ % 4 == 0) {
                    continue;
                }
                addAll(list);
                if (auto* byParent = typeinfo_cast<CCDictionary*>(list)) {
                    for (auto [parent, children] : CCDictionaryExt<int, CCObject*>(byParent)) {
                        addAll(children);
                    }
                }
            }
            return objects;
        }

        bool mattersToRuns(GameObject* object, std::unordered_set<int> const& whole, std::unordered_set<GameObject*> const& linked) {
            auto groups = groupsOf(object);
            switch (object->getType()) {
                case GameObjectType::Solid:
                case GameObjectType::Hazard:
                case GameObjectType::Slope:
                    return !groups.empty() || typeid(*object) != typeid(GameObject);
                case GameObjectType::Decoration:
                    return !groups.empty() && (typeinfo_cast<EffectGameObject*>(object) || object->m_hasGroupParentsString ||
                        linked.contains(object) || std::ranges::any_of(groups, [&](int group) { return whole.contains(group); }));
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
                // The part of the offsets above that comes from area effects.
                object->m_unk2A8 != 0 || object->m_unk2B0 != 0 || object->m_unk2BC != 0 || object->m_unk2C0 != 0 ||
                // The steps in which it was last moved, changed by an area effect, and turned or scaled.
                object->m_unk4C4 != -1 || object->m_unk4C8 != -1 || object->m_unk4CC != -1 ||
                object->m_scaleX != object->m_startScaleX || object->m_scaleY != object->m_startScaleY ||
                object->m_fRotationX != object->m_startRotationX || object->m_fRotationY != object->m_startRotationY;
        }

        // The same for triggers and other objects that can be activated.
        bool enhancedChanged(GameObject const* plain) {
            auto const* object = static_cast<EnhancedGameObject const*>(plain);
            return plainChanged(plain) || object->m_activated || object->m_activatedByPlayer1 ||
                object->m_activatedByPlayer2 || object->m_poweredOn || object->m_state != 0 || object->m_animateOnTrigger ||
                // The step in which its position was last saved.
                object->m_unk4C0 != -1;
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
        auto uses = groupUses(layer);
        auto linked = linkedObjects(layer);
        std::unordered_set<GameObject*> needed;
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            if (mattersToRuns(object, uses.whole, linked)) {
                needed.insert(object);
            }
        }
        addCenters(layer, uses, needed);
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            if (needed.contains(object)) {
                m_objects.push_back({object, changeCheck(object)});
            }
        }
        for (auto* groups : {&layer->m_groups, &layer->m_staticGroups, &layer->m_optimizedGroups}) {
            for (size_t id = 1; id < groups->size(); ++id) {
                if (!uses.whole.contains(static_cast<int>(id))) {
                    strip((*groups)[id], needed);
                }
            }
        }
        // Made for the group with each combination of two options, which are in the millions of the key.
        for (auto const& [key, place] : layer->m_targetGroups) {
            if (place.first > 0 && !uses.whole.contains(key % 1000000)) {
                strip(static_cast<CCArray*>(layer->m_targetGroupsArray->objectAtIndex(place.first - 1)), needed);
            }
        }
        std::ranges::copy_if(layer->m_dynamicSaveObjects, std::back_inserter(m_dynamicSaveObjects),
            [&](GameObject* object) { return needed.contains(object); });
        std::swap(layer->m_dynamicSaveObjects, m_dynamicSaveObjects);
        log::info("solver: runs depend on {} of {} objects, {} groups are leaner", m_objects.size(), layer->m_objects->count(),
            m_groups.size());
    }

    LeanLevel::~LeanLevel() {
        for (auto& [group, full] : m_groups) {
            std::swap(group->data, full->data);
        }
        std::swap(m_layer->m_dynamicSaveObjects, m_dynamicSaveObjects);
    }

    void LeanLevel::strip(CCArray* group, std::unordered_set<GameObject*> const& needed) {
        if (!group) {
            return;
        }
        Ref<CCArray> other = CCArray::create();
        for (auto* object : CCArrayExt<GameObject*>(group)) {
            if (needed.contains(object)) {
                other->addObject(object);
            }
        }
        if (other->count() < group->count()) {
            std::swap(group->data, other->data);
            m_groups.push_back({group, other});
        }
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
