#pragma once

#include "practice_fix.hpp"

#include <Geode/Geode.hpp>

#include <map>
#include <set>
#include <string>
#include <vector>

// Records the player and the objects around it at every tick of the final check, compares the playback with that and
// logs where each value differs first.
namespace autotest {
    class Trace {
    public:
        void check(PlayLayer* layer) {
            if (layer->m_gameState.m_currentProgress <= 2) {
                m_ticks.clear();
                m_reported.clear();
            }
            m_ticks.insert_or_assign(layer->m_gameState.m_currentProgress, capture(layer));
        }

        void play(PlayLayer* layer) {
            m_progress = layer->m_gameState.m_currentProgress;
            auto expected = m_ticks.find(m_progress);
            if (expected == m_ticks.end() || m_reported.size() >= MAX_REPORTS) {
                return;
            }
            auto const& a = expected->second;
            auto b = capture(layer);
            for (int i = 0; i < 2; ++i) {
                std::string owner = i ? "player 2" : "player 1";
                comparePlayers(owner, a.players[i], b.players[i]);
                compare(owner, "rotation", a.rotations[i], b.rotations[i]);
            }
            compare("game", "random", a.random, b.random);
            compare("game", "time", a.time, b.time);
            compare("game", "extra delta", a.extraDelta, b.extraDelta);
            compare("game", "command index", a.commandIndex, b.commandIndex);
            for (auto const& [object, state] : a.objects) {
                if (auto other = b.objects.find(object); other != b.objects.end()) {
                    compareObjects(object, state, other->second);
                }
            }
        }

    private:
        static constexpr size_t MAX_REPORTS = 200;
        static constexpr double NEAR_PLAYER = 150;

        struct ObjectState {
            double x, y;
            float rotation, scaleX, scaleY, rectX, rectY, rectWidth, rectHeight, lastX, lastY, boxX, boxY;
            bool disabled, off, rectDirty, boxDirty, activated;
            int step;
        };

        struct Tick {
            std::array<practice_fix::Snapshot, 2> players;
            std::array<float, 2> rotations;
            uint64_t random;
            double time;
            double extraDelta;
            unsigned commandIndex;
            std::map<GameObject*, ObjectState> objects;
        };

        Tick capture(PlayLayer* layer) {
            Tick tick{{practice_fix::capture(layer->m_player1), practice_fix::capture(layer->m_player2)},
                {layer->m_player1->getRotation(), layer->m_player2->getRotation()}, GameToolbox::getfast_srand(),
                layer->m_gameState.m_levelTime, layer->m_extraDelta, layer->m_gameState.m_commandIndex, {}};
            if (m_solid.empty()) {
                for (auto* object : geode::cocos::CCArrayExt<GameObject*>(layer->m_objects)) {
                    if (auto type = object->getType(); type != GameObjectType::Decoration && type != GameObjectType::Modifier) {
                        m_solid.push_back(object);
                    }
                }
            }
            // Only fields: the getters would refresh what they return.
            for (auto* o : m_solid) {
                if (std::abs(o->m_positionX - layer->m_player1->m_position.x) < NEAR_PLAYER) {
                    auto* box = o->m_orientedBox;
                    tick.objects.emplace(o, ObjectState{o->m_positionX, o->m_positionY, o->m_fRotationX, o->m_scaleX, o->m_scaleY,
                        o->m_objectRect.origin.x, o->m_objectRect.origin.y, o->m_objectRect.size.width, o->m_objectRect.size.height,
                        o->m_lastPosition.x, o->m_lastPosition.y, box ? box->m_corners[0].x : 0, box ? box->m_corners[0].y : 0,
                        o->m_isDisabled, o->m_isGroupDisabled, o->m_isObjectRectDirty, o->m_isOrientedBoxDirty, o->m_isActivated,
                        o->m_unk4C4});
                }
            }
            return tick;
        }

        template <class T>
        void compare(std::string const& owner, char const* name, T const& a, T const& b) {
            if constexpr (std::is_arithmetic_v<T>) {
                if (a != b && m_reported.insert(owner + name).second) {
                    geode::log::info("trace: progress {}: {} {}: check {}, playback {}", m_progress, owner, name, a, b);
                }
            } else if constexpr (std::is_same_v<T, cocos2d::CCPoint>) {
                compare(owner + " " + name, "x", a.x, b.x);
                compare(owner + " " + name, "y", a.y, b.y);
            } else if (std::memcmp(&a, &b, sizeof(T)) != 0 && m_reported.insert(owner + name).second) {
                geode::log::info("trace: progress {}: {} {} differs", m_progress, owner, name);
            }
        }

        void comparePlayers(std::string const& owner, practice_fix::Snapshot const& a, practice_fix::Snapshot const& b) {
#define PLAIN_FIELD(name) compare(owner, #name, a.name, b.name);
#define CONTAINER_FIELD(name) compare(owner, #name " size", a.name.size(), b.name.size());
#include "player_fields.inc"
#undef PLAIN_FIELD
#undef CONTAINER_FIELD
        }

        void compareObjects(GameObject* object, ObjectState const& a, ObjectState const& b) {
            auto owner = fmt::format("object {} at {:.0f},{:.0f}", object->m_objectID, object->m_startPosition.x, object->m_startPosition.y);
#define FIELD(name) compare(owner, #name, a.name, b.name);
            FIELD(x) FIELD(y) FIELD(rotation) FIELD(scaleX) FIELD(scaleY) FIELD(rectX) FIELD(rectY) FIELD(rectWidth)
            FIELD(rectHeight) FIELD(lastX) FIELD(lastY) FIELD(boxX) FIELD(boxY) FIELD(disabled) FIELD(off) FIELD(rectDirty)
            FIELD(boxDirty) FIELD(activated) FIELD(step)
#undef FIELD
        }

        std::map<unsigned, Tick> m_ticks;
        std::vector<GameObject*> m_solid;
        std::set<std::string> m_reported;
        unsigned m_progress = 0;
    };
}
