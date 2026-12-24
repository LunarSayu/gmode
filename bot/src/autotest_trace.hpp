#pragma once

#include "practice_fix.hpp"

#include <Geode/Geode.hpp>

#include <bit>
#include <map>
#include <string>
#include <vector>

// Records the player and the objects around it at every tick of the final check, compares the playback with that and
// logs where values differ.
namespace autotest {
    class Trace {
    public:
        void check(PlayLayer* layer) {
            if (layer->m_gameState.m_currentProgress <= 2) {
                m_ticks.clear();
                m_differences.clear();
                m_reports = 0;
            }
            if (layer->m_gameState.m_currentProgress <= LAST_PROGRESS) {
                m_ticks.insert_or_assign(layer->m_gameState.m_currentProgress, capture(layer));
            }
        }

        void play(PlayLayer* layer) {
            m_progress = layer->m_gameState.m_currentProgress;
            auto expected = m_ticks.find(m_progress);
            if (expected == m_ticks.end() || m_reports >= MAX_REPORTS) {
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
            compare("game", "total time", a.totalTime, b.totalTime);
            compare("game", "extra delta", a.extraDelta, b.extraDelta);
            compare("game", "command index", a.commandIndex, b.commandIndex);
            compare("game", "time warp", a.timeWarp, b.timeWarp);
            compare("game", "camera", a.camera, b.camera);
            for (auto const& [object, state] : a.objects) {
                if (auto other = b.objects.find(object); other != b.objects.end()) {
                    compareObjects(object, state, other->second);
                }
            }
        }

    private:
        static constexpr size_t MAX_REPORTS = 1000;
        // A tick takes about ten kilobytes.
        static constexpr unsigned LAST_PROGRESS = 60000;
        static constexpr double NEAR_PLAYER = 150;

        struct ObjectState {
            double x, y;
            float rotation, scaleX, scaleY, lastX, lastY;
            bool disabled, off;
        };

        struct Tick {
            std::array<practice_fix::Snapshot, 2> players;
            std::array<float, 2> rotations;
            uint64_t random;
            double time;
            double totalTime;
            double extraDelta;
            unsigned commandIndex;
            float timeWarp;
            cocos2d::CCPoint camera;
            std::map<GameObject*, ObjectState> objects;
        };

        Tick capture(PlayLayer* layer) {
            Tick tick{{practice_fix::capture(layer->m_player1), practice_fix::capture(layer->m_player2)},
                {layer->m_player1->getRotation(), layer->m_player2->getRotation()}, GameToolbox::getfast_srand(),
                layer->m_gameState.m_levelTime, layer->m_gameState.m_totalTime, layer->m_extraDelta, layer->m_gameState.m_commandIndex, layer->m_gameState.m_timeWarp,
                layer->m_gameState.m_cameraPosition, {}};
            if (m_solid.empty()) {
                for (auto* object : geode::cocos::CCArrayExt<GameObject*>(layer->m_objects)) {
                    if (auto type = object->getType(); type != GameObjectType::Decoration && type != GameObjectType::Modifier) {
                        m_solid.push_back(object);
                    }
                }
            }
            // Only fields: getters could refresh what they return.
            for (auto* o : m_solid) {
                if (std::abs(o->m_positionX - layer->m_player1->m_position.x) < NEAR_PLAYER) {
                    tick.objects.emplace(o, ObjectState{o->m_positionX, o->m_positionY, o->m_fRotationX, o->m_scaleX, o->m_scaleY,
                        o->m_lastPosition.x, o->m_lastPosition.y, o->m_isDisabled, o->m_isGroupDisabled});
                }
            }
            return tick;
        }

        // The first, second, fourth, eighth... difference of a value: enough to see whether it goes away.
        bool isNews(std::string const& value) {
            bool news = std::has_single_bit(++m_differences[value]);
            m_reports += news;
            return news;
        }

        template <class T>
        void compare(std::string const& owner, char const* name, T const& a, T const& b) {
            if constexpr (std::is_arithmetic_v<T>) {
                if (a != b && isNews(owner + name)) {
                    geode::log::info("trace: progress {}: {} {}: check {}, playback {}", m_progress, owner, name, a, b);
                }
            } else if constexpr (std::is_same_v<T, cocos2d::CCPoint>) {
                compare(owner + " " + name, "x", a.x, b.x);
                compare(owner + " " + name, "y", a.y, b.y);
            } else if (std::memcmp(&a, &b, sizeof(T)) != 0 && isNews(owner + name)) {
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
            FIELD(x) FIELD(y) FIELD(rotation) FIELD(scaleX) FIELD(scaleY) FIELD(lastX) FIELD(lastY) FIELD(disabled) FIELD(off)
#undef FIELD
        }

        std::map<unsigned, Tick> m_ticks;
        std::vector<GameObject*> m_solid;
        std::map<std::string, unsigned> m_differences;
        size_t m_reports = 0;
        unsigned m_progress = 0;
    };
}
