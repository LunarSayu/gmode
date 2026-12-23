// TEMP dev harness, not for commit: <save dir>/autotest with a main level id opens it and runs the solver.
#include "bot.hpp"
#include "solver.hpp"

#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <asp/fs/fs.hpp>
#include <functional>
#include <thread>

using namespace geode::prelude;

namespace {
    bool pending = false;
    bool playOnly = false;
    int limitSeconds = 0;
    solver::Options options;
    int portalEvents = 0;
    std::map<std::string, double> profile;
    int resets = 0;

    void timed(char const* name, auto&& call) {
        auto start = std::chrono::steady_clock::now();
        call();
        profile[name] += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }

    int countCoins(GJBaseGameLayer* layer) {
        int count = 0;
        for (auto [id, object] : CCDictionaryExt<int, GameObject*>(layer->m_collectedItems)) {
            auto type = object->getType();
            count += type == GameObjectType::SecretCoin || type == GameObjectType::UserCoin;
        }
        return count;
    }
}

class $modify(AutotestMenu, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) {
            return false;
        }
        auto path = Mod::get()->getSaveDir() / "autotest";
        auto text = asp::fs::readToString(path);
        if (!text) {
            return true;
        }
        (void)asp::fs::removeFile(path);
        if (text.unwrap().starts_with("find:")) {
            auto wanted = text.unwrap().substr(5);
            for (auto* level : CCArrayExt<GJGameLevel*>(GameLevelManager::sharedState()->getSavedLevels(false, 0))) {
                if (std::string(level->m_levelName).find(wanted) != std::string::npos) {
                    log::info("autotest: saved level {} '{}' by {}, stars {}, data {} bytes", level->m_levelID.value(),
                        std::string(level->m_levelName), std::string(level->m_creatorName), level->m_stars.value(),
                        level->m_levelString.size());
                }
            }
            return true;
        }
        int id = std::atoi(text.unwrap().c_str());
        options.coins = text.unwrap().find("coins") != std::string::npos;
        options.portals = text.unwrap().find("skip") == std::string::npos;
        playOnly = text.unwrap().find("play") != std::string::npos;
        if (auto at = text.unwrap().find("limit"); at != std::string::npos) {
            limitSeconds = std::atoi(text.unwrap().c_str() + at + 5);
        }
        log::info("autotest: level {}, coins {}, portals {}", id, options.coins, options.portals);
        for (int main = 1; main <= 22; ++main) {
            auto* level = GameLevelManager::sharedState()->getMainLevel(main, true);
            log::info("autotest: main {} {} normal {}%, coins {}", main, std::string(level->m_levelName),
                level->m_normalPercent.value(), GameStatsManager::sharedState()->getCollectedCoinsForLevel(level));
        }
        pending = true;
        Loader::get()->queueInMainThread([id] {
            auto* manager = GameLevelManager::sharedState();
            auto* level = id > 1000 ? manager->getSavedLevel(id) : manager->getMainLevel(id, false);
            if (!level) {
                log::info("autotest: level {} is not saved locally", id);
                pending = false;
                return;
            }
            log::info("autotest: opening {} '{}', data {} bytes", id, std::string(level->m_levelName), level->m_levelString.size());
            CCDirector::get()->replaceScene(PlayLayer::scene(level, false));
        });
        return true;
    }
};

class $modify(AutotestBase, GJBaseGameLayer) {
    void gameEventTriggered(GJGameEvent event, int material, int playerID) {
        if (!solver::active() && (event == GJGameEvent::UserCoin || event == GJGameEvent::PickupItem)) {
            log::info("autotest: playback event {} at progress {}", static_cast<int>(event), m_gameState.m_currentProgress);
        }
        auto id = static_cast<int>(event);
        if (!solver::active() && ((id >= 26 && id <= 33) || id == 10 || id == 11 || (id >= 50 && id <= 52) || (id >= 55 && id <= 58))) {
            ++portalEvents;
        }
        GJBaseGameLayer::gameEventTriggered(event, material, playerID);
    }

    void update(float dt) {
        unsigned before = m_gameState.m_currentProgress;
        GJBaseGameLayer::update(dt);
        if (!solver::active() && before < 2000 && m_gameState.m_currentProgress >= 2000) {
            std::map<std::string, int> counts;
            std::function<void(CCNode*)> visit = [&](CCNode* node) {
                if (auto* object = typeinfo_cast<GameObject*>(node); object && (object->m_objectID == 44)) {
                    auto* parent = node->getParent();
                    counts[fmt::format("id {} in {} z {}", object->m_objectID, parent ? typeid(*parent).name() : "none", parent ? parent->getZOrder() : 0)]++;
                }
                for (auto* child : CCArrayExt<CCNode*>(node->getChildren())) {
                    visit(child);
                }
            };
            visit(CCScene::get());
            for (auto const& [name, count] : counts) {
                log::info("autotest: scene has {} x {}", count, name);
            }
            int inObjects = 0;
            for (auto* object : CCArrayExt<GameObject*>(m_objects)) {
                inObjects += object->m_objectID == 44;
            }
            log::info("autotest: checkpoint array {}, objects {}, diamonds in m_objects {}",
                PlayLayer::get()->m_checkpointArray->count(), m_objects->count(), inObjects);
        }
    }

    void resetAudio() { timed("resetAudio", [&] { GJBaseGameLayer::resetAudio(); }); }
    void resetCamera() { timed("resetCamera", [&] { GJBaseGameLayer::resetCamera(); }); }
    void resetLevelVariables() { timed("resetLevelVariables", [&] { GJBaseGameLayer::resetLevelVariables(); }); }
    void resetActiveEnterEffects() { timed("resetActiveEnterEffects", [&] { GJBaseGameLayer::resetActiveEnterEffects(); }); }
    void resetPlayer() { timed("resetPlayer", [&] { GJBaseGameLayer::resetPlayer(); }); }
};

class $modify(AutotestPlay, PlayLayer) {
    void levelComplete() {
        int collected = countCoins(this);
        PlayLayer::levelComplete();
        log::info("autotest: completed, portal events {}, collected items coins {}; saved normal {}%, saved coins {}",
            portalEvents, collected,
            m_level->m_normalPercent.value(), GameStatsManager::sharedState()->getCollectedCoinsForLevel(m_level));
    }

    void loadFromCheckpoint(CheckpointObject* checkpoint) {
        timed("loadFromCheckpoint", [&] { PlayLayer::loadFromCheckpoint(checkpoint); });
    }
    void startMusic() { timed("startMusic", [&] { PlayLayer::startMusic(); }); }
    void updateAttempts() { timed("updateAttempts", [&] { PlayLayer::updateAttempts(); }); }
    void toggleGlitter(bool visible) { timed("toggleGlitter", [&] { PlayLayer::toggleGlitter(visible); }); }

    void resetLevel() {
        timed("resetLevel", [&] { PlayLayer::resetLevel(); });
        if (++resets % 2000 == 0) {
            for (auto const& [name, seconds] : profile) {
                log::info("autotest: profile after {} resets: {} {:.2f}s", resets, name, seconds);
            }
        }
    }

    void startGame() {
        PlayLayer::startGame();
        portalEvents = 0;
        if (pending) {
            pending = false;
            Loader::get()->queueInMainThread([] { playOnly ? bot::play() : solver::start(options); });
            if (limitSeconds > 0) {
                std::thread([] {
                    std::this_thread::sleep_for(std::chrono::seconds(limitSeconds));
                    Loader::get()->queueInMainThread([] {
                        if (solver::active()) {
                            solver::stop();
                        }
                    });
                }).detach();
            }
        }
    }
};
