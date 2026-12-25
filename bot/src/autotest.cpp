// Development harness, built only with `build.ps1 -Autotest`: <save dir>/autotest with a level id runs the solver.
#include "autotest_profiler.hpp"
#include "autotest_trace.hpp"
#include "bot.hpp"
#include "level_queue.hpp"
#include "level_search.hpp"
#include "macro.hpp"
#include "solver.hpp"

#include <Geode/Geode.hpp>
#include <Geode/modify/AppDelegate.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/utils/general.hpp>
#include <asp/fs/fs.hpp>
#include <imgui-cocos.hpp>

using namespace geode::prelude;

namespace {
    bool pending = false;
    bool playOnly = false;
    bool recheck = false;
    bool searchOnly = false;
    bool probe = false;
    bool dump = false;
    bool profiling = false;
    autotest::Profiler profiler;
    bool quitAfter = false;
    bool running = false;
    bool wasPlaying = false;
    uint64_t probeTicks = 0;
    int probeFrames = 0;
    // A checksum of the player's way through the first ticks of a search: equal sums mean equal physics.
    constexpr uint64_t CHECKED_TICKS = 40000;
    // With "trace", compares the playback with the final check.
    bool tracing = false;
    autotest::Trace trace;
    // "slow300" draws out every frame of the playback to that many milliseconds, like a busy computer.
    int slowFrame = 0;

    // "clocks10" rechecks the saved macro ten times, with the clock that runs on over all attempts set further each time.
    int clocksLeft = 0;
    constexpr double CLOCK_STEP = 101.7;

    // "leftovers12000 limit60" plays the saved macro up to that progress, searches for a minute and plays it again, to find
    // what a search leaves behind in the level.
    unsigned leftoversUntil = 0;
    enum class Leftovers { Before, Search, After } leftovers = Leftovers::Before;
    std::chrono::steady_clock::time_point playbackStart;

    uint64_t wayTicks = 0;
    uint64_t waySum = 0;
    solver::Options options;
    int portalEvents = 0;
    std::map<std::string, double> profile;
    int resets = 0;

    // "pause200" stops the search after 200 attempts and resumes it a little later.
    int pauseAfter = 0;
    std::optional<std::chrono::steady_clock::time_point> resumeAt;
    constexpr auto PAUSE_LENGTH = std::chrono::seconds(5);

    void pauseAndResume() {
        if (pauseAfter > 0 && solver::active() && solver::progress().attempts >= pauseAfter) {
            pauseAfter = 0;
            resumeAt = std::chrono::steady_clock::now() + PAUSE_LENGTH;
            log::info("autotest: stopping the search after {} attempts", solver::progress().attempts);
            Loader::get()->queueInMainThread([] { solver::stop(); });
        } else if (resumeAt && !solver::active() && std::chrono::steady_clock::now() >= *resumeAt) {
            // Stays set until the search runs again: the test would end as stopped before that.
            resumeAt = std::chrono::steady_clock::time_point::max();
            log::info("autotest: resuming the search, can resume {}", solver::canResume());
            Loader::get()->queueInMainThread([] {
                solver::resume(options.timeLimit);
                resumeAt.reset();
            });
        }
    }

    void timed(char const* name, auto&& call) {
        auto start = std::chrono::steady_clock::now();
        call();
        profile[name] += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }

    // The levels shipped with the game: the classic ones, The Challenge and the platformer towers.
    bool isMainLevel(int id) {
        return id <= 22 || id == 3001 || (id >= 5001 && id <= 5004);
    }

    int numberAfter(std::string const& text, char const* word) {
        auto at = text.find(word);
        return at == std::string::npos ? 0 : std::atoi(text.c_str() + at + std::strlen(word));
    }

    asp::fs::Path stopFile() {
        return Mod::get()->getSaveDir() / "autotest-stop";
    }

    // Writes every object as the game sees it to <save dir>/dump-<level id>.csv.
    void dumpObjects(PlayLayer* layer) {
        std::string text = "id,type,x,y,width,height,rotation,disabled,groups,target,center,item,class,passable,notouch,events,save\n";
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            auto rect = object->getObjectRect();
            std::string groups;
            for (int i = 0; object->m_groups && i < object->m_groupCount; ++i) {
                groups += fmt::format("{}{}", i ? "." : "", (*object->m_groups)[i]);
            }
            auto* effect = typeinfo_cast<EffectGameObject*>(object);
            std::string events;
            if (auto* link = typeinfo_cast<EventLinkTrigger*>(object)) {
                for (int event : link->m_eventIDs) {
                    events += fmt::format("{}{}", events.empty() ? "" : ".", event);
                }
            }
            // What the editor would save for a trigger, with its own commas kept out of the columns.
            std::string save = effect ? std::string(object->getSaveString(layer)) : std::string();
            std::ranges::replace(save, ',', ';');
            text += fmt::format("{},{},{:.1f},{:.1f},{:.1f},{:.1f},{:.0f},{},{},{},{},{},{},{},{},{},{}\n", object->m_objectID,
                static_cast<int>(object->getType()), rect.getMidX(), rect.getMidY(), rect.size.width, rect.size.height,
                object->getRotation(), static_cast<int>(object->m_isGroupDisabled), groups, effect ? effect->m_targetGroupID : 0,
                effect ? effect->m_centerGroupID : 0, effect ? effect->m_itemID : 0, typeid(*object).name(),
                static_cast<int>(object->m_isPassable), static_cast<int>(object->m_isNoTouch), events, save);
        }
        auto path = Mod::get()->getSaveDir() / fmt::format("dump-{}.csv", layer->m_level->m_levelID.value());
        (void)asp::fs::write(path, text);
        log::info("autotest: dumped {} objects", layer->m_objects->count());
    }

    void endTest(char const* result) {
        running = false;
        profiler.stop();
        log::info("autotest: finished, {}", result);
        if (quitAfter) {
            Loader::get()->queueInMainThread([] { utils::game::exit(true); });
        }
    }

    // Works in menus as well as in levels: ends the test when the stop file appears, or when its level has not
    // started in time.
    class Watchdog : public CCObject {
    public:
        void update(float dt) override {
            m_sinceCheck += dt;
            m_waited += dt;
            if (m_sinceCheck < 1) {
                return;
            }
            m_sinceCheck = 0;
            if (asp::fs::exists(stopFile())) {
                (void)asp::fs::removeFile(stopFile());
                endTest("stopped by file");
            } else if (pending && m_waited > START_TIMEOUT) {
                pending = false;
                endTest("the level did not start");
            }
        }

    private:
        static constexpr float START_TIMEOUT = 90;
        float m_sinceCheck = 0;
        float m_waited = 0;
    };

    // Checks the saved macro of the level again and plays it.
    void recheckMacro() {
        auto saved = macro::load(PlayLayer::get()->m_level);
        if (!saved) {
            endTest("no macro");
            return;
        }
        solver::recheck(std::move(saved).unwrap().inputs);
    }

    void openLevel(int id) {
        auto* manager = GameLevelManager::sharedState();
        auto* level = isMainLevel(id) ? manager->getMainLevel(id, false) : manager->getSavedLevel(id);
        if (!level || (!isMainLevel(id) && level->m_levelString.empty())) {
            endTest("the level has no data");
            return;
        }
        log::info("autotest: opening {} '{}', data {} bytes", id, std::string(level->m_levelName), level->m_levelString.size());
        CCDirector::get()->replaceScene(PlayLayer::scene(level, false));
    }

    // "queue 4 solve insane limit90" lets the bot find the way through levels of that difficulty.
    queue::Settings queueSettings(std::string const& text) {
        queue::Settings settings{.goal = numberAfter(text, "queue")};
        if (text.find("solve") == std::string::npos) {
            return settings;
        }
        settings.filter = {.mode = queue::Mode::Solve, .length = queue::Length::Medium};
        settings.timeLimit = numberAfter(text, "limit");
        settings.coins = text.find("coins") != std::string::npos;
        constexpr std::array NAMES{"easy", "normal", "hard ", "harder", "insane", "demon"};
        for (size_t i = 0; i < NAMES.size(); ++i) {
            if (text.find(NAMES[i]) != std::string::npos) {
                settings.filter.difficulty = static_cast<queue::Difficulty>(i + 1);
            }
        }
        if (text.find("platformer") != std::string::npos) {
            settings.filter.length = queue::Length::Platformer;
        }
        return settings;
    }

    // "queue 5" plays five auto levels, "queue resume" goes on with the saved queue.
    // `attempts` levels are enough, beaten or not.
    void waitForQueue(size_t attempts) {
        auto const& queue = level_queue::state();
        if (queue.running() && queue.save().recent.size() < attempts) {
            Loader::get()->queueInMainThread([attempts] { waitForQueue(attempts); });
            return;
        }
        level_queue::stop();
        for (auto const& entry : queue.save().recent) {
            log::info("autotest: {} {} '{}' {}", entry.completed ? "BEATEN" : "FAILED", entry.id, entry.name, entry.note);
        }
        endTest("queue ended");
    }

    void probeSearch(size_t index);

    void probeSearchAt(std::chrono::steady_clock::time_point when, size_t index) {
        if (std::chrono::steady_clock::now() >= when) {
            probeSearch(index);
        } else {
            Loader::get()->queueInMainThread([when, index] { probeSearchAt(when, index); });
        }
    }

    // "queue probe" finds out which part of the search by name the server refuses.
    void probeSearch(size_t index) {
        using queue::Search;
        static std::array<Search, 5> const searches{{
            {.query = "auto", .uncompletedOnly = false},
            {.query = "auto", .length = "0", .uncompletedOnly = false},
            {.query = "auto", .unratedOnly = true, .uncompletedOnly = false},
            {.query = "auto"},
            {.length = "0", .unratedOnly = true, .uncompletedOnly = false},
        }};
        if (index == searches.size()) {
            endTest("search probe done");
            return;
        }
        auto const& search = searches[index];
        log::info("autotest: search {}: name '{}', length {}, unrated only {}, uncompleted only {}", index + 1, search.query,
            search.length, search.unratedOnly, search.uncompletedOnly);
        level_search::search(search, 0, [index](std::optional<level_search::Page> page, bool answered) {
            log::info("autotest: search {}: {} levels of {}, answered {}", index + 1, page ? page->levels.size() : 0,
                page ? page->total : 0, answered);
            probeSearchAt(std::chrono::steady_clock::now() + std::chrono::seconds(8), index + 1);
        });
    }

    // Main levels keep secret coins, online ones user coins, pending until the creator's coins are verified.
    int savedCoins(GJGameLevel* level) {
        auto* stats = GameStatsManager::sharedState();
        int count = 0;
        for (int coin = 1; coin <= 3; ++coin) {
            auto const* key = level->getCoinKey(coin);
            count += stats->hasSecretCoin(key) || stats->hasUserCoin(key) || stats->hasPendingUserCoin(key);
        }
        return count;
    }

    size_t countNodes(CCNode* node) {
        size_t count = 1;
        for (auto* child : CCArrayExt<CCNode*>(node->getChildren())) {
            count += countNodes(child);
        }
        return count;
    }

    void leftoversTick(PlayLayer* layer) {
        if (bot::mode() != bot::Mode::Playing || leftovers == Leftovers::Search) {
            return;
        }
        unsigned progress = layer->m_gameState.m_currentProgress;
        if (progress <= 2) {
            playbackStart = std::chrono::steady_clock::now();
        }
        leftovers == Leftovers::Before ? trace.check(layer) : trace.play(layer);
        if (progress < leftoversUntil) {
            return;
        }
        log::info("autotest: played up to progress {} in {:.1f} s, {} nodes in the level", progress,
            std::chrono::duration<double>(std::chrono::steady_clock::now() - playbackStart).count(), countNodes(layer));
        if (leftovers == Leftovers::After) {
            endTest("the macro held after the search");
            return;
        }
        leftovers = Leftovers::Search;
        Loader::get()->queueInMainThread([] {
            bot::stop();
            solver::start(options);
        });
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

// A test goes on from the start of the game to its end even if somebody minimizes the window.
class $modify(AutotestApp, AppDelegate) {
    void applicationDidEnterBackground() {}
    void applicationWillEnterForeground() {}
};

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
        CCDirector::get()->getScheduler()->scheduleUpdateForTarget(new Watchdog(), 0, false);
        if (text.unwrap().find("menu") != std::string::npos) {
            ImGuiCocos::get().setVisible(true);
        }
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
        if (text.unwrap().starts_with("queue")) {
            quitAfter = text.unwrap().find("quit") != std::string::npos;
            if (text.unwrap().find("probe") != std::string::npos) {
                Loader::get()->queueInMainThread([] { probeSearch(0); });
                return true;
            }
            bool resume = text.unwrap().find("resume") != std::string::npos;
            auto settings = queueSettings(text.unwrap());
            Loader::get()->queueInMainThread([resume, settings] {
                log::info("autotest: queue starts, completed online levels {}", level_queue::completedInGame());
                resume ? level_queue::resume(level_queue::state().save().settings) : level_queue::start(settings);
                waitForQueue(settings.filter.mode == queue::Mode::Solve ? settings.goal : SIZE_MAX);
            });
            return true;
        }
        int id = std::atoi(text.unwrap().c_str());
        options.coins = text.unwrap().find("coins") != std::string::npos;
        options.portals = text.unwrap().find("skip") == std::string::npos;
        playOnly = text.unwrap().find("play") != std::string::npos;
        recheck = text.unwrap().find("recheck") != std::string::npos;
        options.timeLimit = numberAfter(text.unwrap(), "limit");
        // Without "resume" a test searches from nothing, so that runs can be compared.
        options.fromSaved = text.unwrap().find("resume") != std::string::npos;
        pauseAfter = numberAfter(text.unwrap(), "pause");
        probe = text.unwrap().find("probe") != std::string::npos;
        dump = text.unwrap().find("dump") != std::string::npos;
        profiling = text.unwrap().find("profile") != std::string::npos;
        tracing = text.unwrap().find("trace") != std::string::npos;
        leftoversUntil = numberAfter(text.unwrap(), "leftovers");
        clocksLeft = numberAfter(text.unwrap(), "clocks");
        recheck = recheck || clocksLeft > 0;
        slowFrame = numberAfter(text.unwrap(), "slow");
        searchOnly = text.unwrap().find("search") != std::string::npos;
        quitAfter = text.unwrap().find("quit") != std::string::npos;
        log::info("autotest: level {}, coins {}, portals {}", id, options.coins, options.portals);
        pending = true;
        Loader::get()->queueInMainThread([id] {
            auto* saved = GameLevelManager::sharedState()->getSavedLevel(id);
            if (isMainLevel(id) || (saved && !saved->m_levelString.empty())) {
                openLevel(id);
                return;
            }
            log::info("autotest: downloading {}", id);
            level_search::download(id, [id](bool success, bool) { success ? openLevel(id) : endTest("no such level"); });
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

    void processQueuedButtons(float dt, bool clearInputQueue) {
        ++probeTicks;
        if (clocksLeft > 0 && solver::active() && m_gameState.m_currentProgress <= 2) {
            m_gameState.m_totalTime = clocksLeft * CLOCK_STEP;
        }
        if (leftoversUntil && running) {
            leftoversTick(PlayLayer::get());
        } else if (tracing && running) {
            if (recheck ? solver::active() : solver::verifying()) {
                trace.check(PlayLayer::get());
            } else if (bot::mode() == bot::Mode::Playing) {
                trace.play(PlayLayer::get());
            }
        }
        if (solver::active() && wayTicks < CHECKED_TICKS) {
            for (double value : {double(m_player1->m_position.x), double(m_player1->m_position.y), m_player1->m_yVelocity,
                                 double(m_gameState.m_currentProgress)}) {
                waySum = (waySum ^ std::bit_cast<uint64_t>(value)) * 0x100000001b3;
            }
            if (++wayTicks % 10000 == 0) {
                log::info("autotest: way checksum after {} ticks: {:016x}", wayTicks, waySum);
            }
        }
        GJBaseGameLayer::processQueuedButtons(dt, clearInputQueue);
    }

    void update(float dt) {
        GJBaseGameLayer::update(dt);
        if (running) {
            pauseAndResume();
        }
        if (running && clocksLeft > 0 && solver::outcome() == solver::Outcome::Solved) {
            log::info("autotest: rechecked with the clock at {:.1f} s", clocksLeft * CLOCK_STEP);
            bot::stop();
            wasPlaying = false;
            --clocksLeft > 0 ? recheckMacro() : endTest("rechecks done");
            return;
        }
        if (running && leftovers == Leftovers::Search && !solver::active()) {
            if (solver::outcome() == solver::Outcome::GaveUp) {
                leftovers = Leftovers::After;
                Loader::get()->queueInMainThread([] { bot::play(); });
            }
            wasPlaying = false;
            return;
        }
        if (running && !resumeAt && leftovers != Leftovers::After && !solver::active() && (solver::outcome() == solver::Outcome::GaveUp || solver::outcome() == solver::Outcome::Stopped)) {
            endTest("no path found");
        }
        // The playback stops only by dying: levelComplete ends the test itself.
        bool playing = bot::mode() == bot::Mode::Playing;
        if (playing && slowFrame > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(slowFrame));
        }
        if (running && wasPlaying && !playing) {
            endTest("playback died");
        }
        wasPlaying = playing;
        if (running && searchOnly && solver::outcome() == solver::Outcome::Solved) {
            endTest("path found");
        }
        if (!running || !probe) {
            return;
        }
        if (++probeFrames == 1) {
            handleButton(true, static_cast<int>(PlayerButton::Right), true);
        }
        if (probeFrames % 30 == 0) {
            log::info("autotest: probe frame {}, ticks {}, progress {}, step {}, x {:.2f}, level time {:.3f}", probeFrames, probeTicks,
                m_gameState.m_currentProgress, m_gameState.m_commandIndex, m_player1->m_position.x, m_gameState.m_levelTime);
        }
        if (probeFrames == 600) {
            endTest("probe done");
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
            m_level->m_normalPercent.value(), savedCoins(m_level));
        if (running) {
            endTest("level completed");
        }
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
            running = true;
            if (dump) {
                dumpObjects(this);
                endTest("dump done");
                return;
            }
            if (profiling) {
                profiler.start();
            }
            if (!probe) {
                Loader::get()->queueInMainThread([] { recheck ? recheckMacro() : playOnly || leftoversUntil ? bot::play() : solver::start(options); });
            }
        }
    }
};
