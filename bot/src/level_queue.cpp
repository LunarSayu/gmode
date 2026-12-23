#include "level_queue.hpp"
#include "bot.hpp"
#include "core/queue_save.hpp"
#include "level_search.hpp"
#include "solver.hpp"

#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <asp/fs/fs.hpp>

using namespace geode::prelude;
using queue::Command;
using queue::Step;

namespace {
    // The clock skips the time the game was frozen without focus, and never jumps over a time limit.
    constexpr double MAX_FRAME = .25;
    // The end screen shows the reward for a moment before the queue goes on.
    constexpr double END_SCREEN_TIME = 2;
    // Leaves anyway if the end screen has not appeared by then.
    constexpr double END_SCREEN_TIMEOUT = 20;
    constexpr double LEAVE_RETRY = 5;
    // The game writes its save when it is closed; a crash would lose everything since the last save.
    constexpr int COMPLETIONS_PER_SAVE = 10;

    // GameStatsManager::completedLevel counts online levels under this key.
    constexpr auto COMPLETED_ONLINE_KEY = "4";

    struct State {
        queue::Queue queue;
        double clock = 0;
        // Whether the queue was running a frame ago.
        bool wasRunning = false;
        // The solver starts once the player is alive again, and `solving` is true from then on.
        bool solveWanted = false;
        bool solving = false;
        bool playbackDied = false;
        // The retry popup closed last; kept so that the next one cannot get the same address.
        Ref<RetryLevelLayer> retried;
        // Inside the game's levelComplete, which leaves some levels by itself.
        bool completing = false;
        // Leaving a level: not before `leaveAt`, and `endShown` once the end screen has been seen.
        double leaveAt = 0;
        bool endShown = false;
        int unsaved = 0;
    };

    asp::fs::Path savePath() {
        return Mod::get()->getSaveDir() / "queue.txt";
    }

    State& state() {
        static State s = [] {
            State loaded;
            if (auto text = asp::fs::readToString(savePath())) {
                if (auto save = queue::parse(text.unwrap())) {
                    loaded.queue = queue::Queue(std::move(*save));
                } else {
                    log::warn("queue: the save file is damaged, starting anew");
                }
            }
            return loaded;
        }();
        return s;
    }

    void writeSave() {
        auto temporary = Mod::get()->getSaveDir() / "queue.tmp";
        auto written = asp::fs::write(temporary, queue::serialize(state().queue.save()));
        if (written) {
            written = asp::fs::rename(temporary, savePath());
        }
        if (!written) {
            log::error("queue: cannot save: {}", written.unwrapErr());
        }
    }

    bool isOurs(PlayLayer* layer) {
        int opened = state().queue.opened();
        return opened != 0 && layer->m_level->m_levelID.value() == opened;
    }

    queue::Scene currentScene() {
        using Type = queue::Scene::Type;
        if (auto* play = PlayLayer::get()) {
            return {Type::Level, play->m_level->m_levelID.value()};
        }
        if (LevelEditorLayer::get()) {
            return {Type::Editor};
        }
        auto* director = CCDirector::get();
        auto* scene = director->getRunningScene();
        bool fading = !scene || director->getNextScene() || typeinfo_cast<CCTransitionScene*>(scene);
        return {fading ? Type::Fade : Type::Menu};
    }

    void stopBot() {
        solver::stop();
        if (bot::mode() != bot::Mode::Idle) {
            bot::stop();
        }
    }

    template <class Layer>
    Layer* findLayer(PlayLayer* play) {
        if (auto* layer = play->getChildByType<Layer>(0)) {
            return layer;
        }
        return play->getParent() ? play->getParent()->getChildByType<Layer>(0) : nullptr;
    }

    void openLevel(int id) {
        auto& s = state();
        auto* level = GameLevelManager::sharedState()->getSavedLevel(id);
        if (!level || level->m_levelString.empty()) {
            s.queue.levelFailed("Нет данных уровня.");
            return;
        }
        if (s.unsaved >= COMPLETIONS_PER_SAVE) {
            s.unsaved = 0;
            GameManager::sharedState()->save(true);
        }
        s.solveWanted = false;
        s.solving = false;
        s.retried = nullptr;
        s.playbackDied = false;
        s.endShown = false;
        s.leaveAt = 0;
        log::info("queue: opening {} '{}'", id, std::string(level->m_levelName));
        // The game goes back to the main menu after the level, not to a page that sends requests of its own.
        GameManager::sharedState()->m_sceneEnum = 0;
        CCDirector::get()->replaceScene(PlayLayer::scene(level, false));
    }

    // Called every frame until the level is gone.
    void leaveLevel() {
        auto& s = state();
        auto* play = PlayLayer::get();
        if (!play) {
            return;
        }
        auto* end = findLayer<EndLevelLayer>(play);
        if (end && !s.endShown) {
            s.endShown = true;
            s.leaveAt = s.clock + END_SCREEN_TIME;
        }
        if (s.clock < s.leaveAt) {
            return;
        }
        s.leaveAt = s.clock + LEAVE_RETRY;
        stopBot();
        if (end) {
            end->onMenu(nullptr);
        } else {
            play->onQuit();
        }
    }

    void carryOut(Command command) {
        auto& s = state();
        switch (command.type) {
            case Command::Type::None:
                break;
            case Command::Type::Search: {
                auto const& save = s.queue.save();
                auto search = queue::searchAt(save.settings.filter, save.stage);
                log::info("queue: searching '{}', difficulty {}, length {}, page {}", search.query, search.difficulty, search.length,
                    save.page);
                level_search::search(search, save.page, [](std::optional<level_search::Page> page, bool answered) {
                    log::info("queue: search {}, {} levels of {}", page ? "done" : "failed", page ? page->levels.size() : 0,
                        page ? page->total : 0);
                    page ? state().queue.pageFound(page->levels, page->total) : state().queue.searchFailed(answered);
                });
                break;
            }
            case Command::Type::Download:
                level_search::download(command.id, [id = command.id](bool success, bool answered) {
                    log::info("queue: download of {} {}", id, success ? "done" : "failed");
                    success ? state().queue.downloaded(id) : state().queue.downloadFailed(answered);
                });
                break;
            case Command::Type::Open:
                openLevel(command.id);
                break;
            case Command::Type::Solve:
                log::info("queue: the bot takes level {}, {} s", command.id, s.queue.solveLimit());
                s.solveWanted = true;
                break;
            case Command::Type::Leave:
                leaveLevel();
                break;
        }
    }

    void startSolver() {
        auto& s = state();
        auto const& settings = s.queue.save().settings;
        s.solveWanted = false;
        s.solving = true;
        solver::start({
            .coins = settings.coins && settings.filter.mode == queue::Mode::Solve,
            .timeLimit = s.queue.solveLimit(),
        });
    }

    // How the search and the playback after it are doing.
    void watchSolver() {
        auto& s = state();
        switch (solver::outcome()) {
            case solver::Outcome::GaveUp:
                s.queue.levelFailed(bot::status());
                break;
            case solver::Outcome::Stopped:
                s.queue.pause("Бот остановлен вручную.");
                break;
            case solver::Outcome::Solved:
                if (s.playbackDied) {
                    s.queue.levelFailed(bot::status());
                } else if (bot::mode() == bot::Mode::Idle) {
                    s.queue.pause("Бот остановлен вручную.");
                }
                break;
            default:
                break;
        }
    }

    void tick(float dt) {
        auto& s = state();
        auto* play = PlayLayer::get();
        // While the player has the level paused, nothing in the queue may time out.
        if (play && s.queue.step() != Step::Leave && findLayer<PauseLayer>(play)) {
            return;
        }
        s.clock += std::min<double>(dt, MAX_FRAME);
        if (play && s.queue.step() == Step::Play) {
            if (s.solving) {
                watchSolver();
            } else if (auto* retry = findLayer<RetryLevelLayer>(play); retry && retry != s.retried) {
                // Shown instead of a restart when auto-retry is off.
                s.retried = retry;
                retry->onReplay(nullptr);
            } else if (s.solveWanted && !play->m_playerDied) {
                startSolver();
            }
        }
        carryOut(s.queue.update(s.clock, currentScene()));
        if (s.queue.takeChanged()) {
            writeSave();
        }
        if (s.wasRunning && !s.queue.running()) {
            if (play && isOurs(play)) {
                stopBot();
            }
            log::info("queue: ended, {} completed, {}", s.queue.save().completed, s.queue.save().message);
        }
        s.wasRunning = s.queue.running();
    }

    class Ticker : public CCObject {
    public:
        void update(float dt) override {
            tick(dt);
        }
    };

    void ensureTicking() {
        static Ticker* ticker = [] {
            auto* created = new Ticker();
            CCDirector::get()->getScheduler()->scheduleUpdateForTarget(created, 0, false);
            return created;
        }();
        (void)ticker;
    }
}

queue::Queue const& level_queue::state() {
    return ::state().queue;
}

void level_queue::start(queue::Settings settings) {
    ::state().leaveAt = 0;
    ::state().queue.start(settings);
    ensureTicking();
}

void level_queue::resume(queue::Settings settings) {
    ::state().leaveAt = 0;
    ::state().queue.resume(settings);
    ensureTicking();
}

void level_queue::pause() {
    ::state().queue.pause("Пауза.");
}

void level_queue::stop() {
    ::state().queue.stop();
    ensureTicking();
}

int level_queue::completedInGame() {
    return GameStatsManager::sharedState()->getStat(COMPLETED_ONLINE_KEY);
}

class $modify(QueuePlayLayer, PlayLayer) {
    void startGame() {
        PlayLayer::startGame();
        auto& s = state();
        if (s.queue.step() != Step::Open || !isOurs(this)) {
            return;
        }
        s.queue.levelStarted();
    }

    void levelComplete() {
        // The solver swallows completions during its search, and practice runs do not count.
        bool real = !solver::active() && !m_isPracticeMode && !m_isTestMode && isOurs(this);
        int id = m_level->m_levelID.value();
        auto& s = state();
        s.completing = true;
        PlayLayer::levelComplete();
        s.completing = false;
        if (!real) {
            return;
        }
        bool counted = GameStatsManager::sharedState()->hasCompletedOnlineLevel(id);
        log::info("queue: level {} completed, counted {}, completed online levels {}", id, counted, level_queue::completedInGame());
        s.unsaved += counted;
        s.leaveAt = s.clock + END_SCREEN_TIMEOUT;
        s.queue.levelCompleted(id, counted);
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        bool wasDead = m_playerDied;
        PlayLayer::destroyPlayer(player, object);
        // GD "kills" the player with an anticheat spike on start; that is not a real death.
        auto& s = state();
        if (wasDead || !m_playerDied || object == m_anticheatSpike || solver::active() || s.queue.step() != Step::Play || !isOurs(this)) {
            return;
        }
        if (s.solving) {
            s.playbackDied = true;
        } else {
            s.queue.playerDied();
        }
    }

    // Losing focus would leave the level paused until somebody comes back.
    void pauseGame(bool unfocused) {
        if (unfocused && state().queue.running() && isOurs(this)) {
            return;
        }
        PlayLayer::pauseGame(unfocused);
    }

    void onQuit() {
        auto& s = state();
        auto step = s.queue.step();
        if (!s.completing && (step == Step::Open || step == Step::Play) && isOurs(this)) {
            s.queue.pause("Ты вышел из уровня.");
        }
        PlayLayer::onQuit();
    }
};
