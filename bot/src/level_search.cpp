#include "level_search.hpp"

#include <Geode/Geode.hpp>
#include <Geode/modify/GameLevelManager.hpp>

#include <utility>

using namespace geode::prelude;

namespace {
    // The reply being handled by the game right now, if the server sent a proper one.
    std::optional<std::string> reply;

    // Takes one of GameLevelManager's delegate slots for the time of a request. The screen that had it stays
    // alive meanwhile, and gets the slot back only if it is still shown.
    template <class Delegate>
    class Slot {
    public:
        void take(Delegate*& slot, Delegate* mine) {
            if (slot != mine) {
                m_owner = slot;
                m_node = typeinfo_cast<CCNode*>(slot);
                slot = mine;
            }
        }

        void giveBack(Delegate*& slot, Delegate* mine) {
            if (slot == mine) {
                slot = m_node && m_node->isRunning() ? m_owner : nullptr;
            }
            m_owner = nullptr;
            m_node = nullptr;
        }

    private:
        Delegate* m_owner = nullptr;
        Ref<CCNode> m_node;
    };

    class Listener : public LevelManagerDelegate, public LevelDownloadDelegate {
    public:
        void search(GJSearchObject* object, std::function<void(std::optional<level_search::Page>, bool)> done) {
            auto* manager = GameLevelManager::sharedState();
            m_key = object->getKey();
            m_total = -1;
            m_searched = std::move(done);
            m_searchSlot.take(manager->m_levelManagerDelegate, this);
            manager->getOnlineLevels(object);
        }

        void download(int id, std::function<void(bool, bool)> done) {
            auto* manager = GameLevelManager::sharedState();
            m_id = id;
            m_downloaded = std::move(done);
            m_downloadSlot.take(manager->m_levelDownloadDelegate, this);
            manager->downloadLevel(id, false, 0);
        }

        void setupPageInfo(std::string info, char const* key) override {
            // "total:offset:count"
            if (m_key == key) {
                m_total = std::atoi(info.c_str());
            }
        }

        void loadLevelsFinished(CCArray* levels, char const* key) override {
            if (m_key != key) {
                return;
            }
            level_search::Page page{.total = m_total};
            auto* manager = GameLevelManager::sharedState();
            auto* stats = GameStatsManager::sharedState();
            for (auto* level : CCArrayExt<GJGameLevel*>(levels)) {
                int id = level->m_levelID.value();
                auto* saved = manager->getSavedLevel(id);
                log::info("queue: found {} '{}', stars {}, length {}", id, std::string(level->m_levelName), level->m_stars.value(),
                    level->m_levelLength);
                page.levels.push_back({
                    .id = id,
                    .name = std::string(level->m_levelName),
                    .completed = stats->hasCompletedOnlineLevel(id),
                    .downloaded = saved && !saved->m_levelString.empty(),
                });
            }
            finishSearch(std::move(page));
        }

        void loadLevelsFinished(CCArray* levels, char const* key, int) override {
            loadLevelsFinished(levels, key);
        }

        void loadLevelsFailed(char const* key) override {
            if (m_key == key) {
                finishSearch(std::nullopt);
            }
        }

        void loadLevelsFailed(char const* key, int) override {
            loadLevelsFailed(key);
        }

        void levelDownloadFinished(GJGameLevel* level) override {
            if (level && level->m_levelID.value() == m_id) {
                finishDownload(true);
            }
        }

        void levelDownloadFailed(int) override {
            finishDownload(false);
        }

    private:
        std::string m_key;
        int m_total = -1;
        int m_id = 0;
        std::function<void(std::optional<level_search::Page>, bool)> m_searched;
        std::function<void(bool, bool)> m_downloaded;
        Slot<LevelManagerDelegate> m_searchSlot;
        Slot<LevelDownloadDelegate> m_downloadSlot;

        void finishSearch(std::optional<level_search::Page> page) {
            m_searchSlot.giveBack(GameLevelManager::sharedState()->m_levelManagerDelegate, this);
            if (auto done = std::exchange(m_searched, nullptr)) {
                if (!page) {
                    log::info("queue: the server {}", reply ? "said '" + reply->substr(0, 60) + "'" : "did not answer");
                }
                done(std::move(page), reply.has_value());
            }
        }

        void finishDownload(bool success) {
            m_downloadSlot.giveBack(GameLevelManager::sharedState()->m_levelDownloadDelegate, this);
            if (auto done = std::exchange(m_downloaded, nullptr)) {
                done(success, reply.has_value());
            }
        }
    };

    Listener& listener() {
        static Listener instance;
        return instance;
    }
}

void level_search::search(queue::Search const& search, int page, std::function<void(std::optional<Page>, bool)> done) {
    // The game itself leaves out the completed levels it still has saved.
    auto type = search.query.empty() ? SearchType::Downloaded : SearchType::Search;
    auto* object = GJSearchObject::create(type, search.query, search.difficulty, search.length, page, /* star */ search.ratedOnly, /* uncompleted */ search.uncompletedOnly, /* featured */ false,
        /* songID */ 0, /* original */ false, /* twoPlayer */ false, /* customSong */ false, /* songFilter */ false,
        /* noStar */ search.unratedOnly, /* coins */ false, /* epic */ false, /* legendary */ false, /* mythic */ false,
        /* onlyCompleted */ false, /* demonFilter */ 0, /* folder */ 0, /* searchMode */ 0);
    listener().search(object, std::move(done));
}

void level_search::download(int id, std::function<void(bool, bool)> done) {
    listener().download(id, std::move(done));
}

class $modify(QueueLevelManager, GameLevelManager) {
    // The game turns a failed connection into the same "-1" that the server sends when it finds nothing.
    void onProcessHttpRequestCompleted(extension::CCHttpClient* client, extension::CCHttpResponse* response) {
        reply.reset();
        if (response && response->isSucceed() && response->getResponseCode() == 200) {
            auto const& data = *response->getResponseData();
            reply = std::string(data.begin(), data.end());
        }
        GameLevelManager::onProcessHttpRequestCompleted(client, response);
        reply.reset();
    }
};
