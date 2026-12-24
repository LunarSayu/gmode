#pragma once

#include <Geode/Geode.hpp>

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

        // PlayLayer::resetLevel for a respawn at a checkpoint.
        void respawn();

    private:
        struct Group {
            geode::Ref<cocos2d::CCArray> group;
            // Holds the content that `group` does not have at the moment, the lean or the full one.
            geode::Ref<cocos2d::CCArray> other;
        };

        void swapContents();

        PlayLayer* m_layer;
        // The objects that runs change or depend on.
        geode::Ref<cocos2d::CCArray> m_objects = cocos2d::CCArray::create();
        std::vector<Group> m_groups;
        std::vector<GameObject*> m_dynamicSaveObjects;
    };
}
