#pragma once

#include <Geode/Geode.hpp>

#include <unordered_set>
#include <vector>

namespace solver::detail {
    // The level without the decoration that no run depends on. Triggers move and toggle whole groups, and on big levels
    // most of what they reach is decoration, which the search neither draws nor touches. While this exists that
    // decoration is taken out of the groups, so it stands still where it starts. The destructor puts it back.
    // Create it from a level that has just been reset.
    class LeanLevel {
    public:
        explicit LeanLevel(PlayLayer* layer);
        ~LeanLevel();
        LeanLevel(LeanLevel const&) = delete;
        LeanLevel& operator=(LeanLevel const&) = delete;

        // PlayLayer::resetLevel for a respawn at that checkpoint.
        void respawn(CheckpointObject* checkpoint);

    private:
        // An object that runs change or depend on, where it starts, and whether it is not as a reset would leave it.
        struct Object {
            GameObject* object;
            cocos2d::CCPoint start;
            bool (*isChanged)(Object const&);
        };

        struct Group {
            geode::Ref<cocos2d::CCArray> group;
            // Holds the full content.
            geode::Ref<cocos2d::CCArray> full;
        };

        static bool isMoved(Object const& entry);
        static bool isTriggerChanged(Object const& entry);
        static bool isPlainChanged(Object const& entry);
        static bool isEnhancedChanged(Object const& entry);
        static Object watch(GameObject* object);

        void strip(cocos2d::CCArray* group, std::unordered_set<GameObject*> const& needed);

        PlayLayer* m_layer;
        std::vector<Object> m_objects;
        std::vector<Group> m_groups;
        std::vector<GameObject*> m_dynamicSaveObjects;
    };
}
