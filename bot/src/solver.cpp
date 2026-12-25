#include "solver.hpp"
#include "bot.hpp"
#include "solver/classic.hpp"
#include "solver/goals.hpp"
#include "solver/platformer.hpp"
#include "solver/polish.hpp"
#include "solver/respawn.hpp"
#include "solver/saved.hpp"
#include "solver/state.hpp"

#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>

using namespace geode::prelude;
using namespace solver::detail;
using solver::Outcome;

solver::detail::State solver::detail::s;

// Go-Explore: an archive of reached cells (stretch of the level, height, game mode), each with a
// practice checkpoint. Every attempt restarts from a promising cell and explores with random inputs.
namespace {
    // Simulation time per rendered frame. Showing a frame takes several ms whatever is on it, and during the search
    // only the menu is: 18 fps are enough for that.
    constexpr auto FRAME_BUDGET = std::chrono::milliseconds(50);
    // Part of a frame of the playback that goes to freeing what the search held.
    constexpr auto FREE_BUDGET = std::chrono::milliseconds(3);
    constexpr float TICK = 1.f / 240.f;
    // How often a long search saves its best way, in case the game crashes.
    constexpr double SAVE_EVERY = 60;
    // Names the run that replays a saved way.
    constexpr auto SAVED_WAY = "saved";

    Outcome lastOutcome = Outcome::None;

    bool isSearching(GJBaseGameLayer* layer) {
        return s.active && layer == PlayLayer::get();
    }

    void restoreSettings() {
        auto* engine = FMODAudioEngine::sharedEngine();
        engine->setBackgroundMusicVolume(s.musicVolume);
        engine->setEffectsVolume(s.sfxVolume);
        CCApplication::sharedApplication()->toggleVerticalSync(s.verticalSync);
    }

    bool replayingSaved(PlayLayer* layer) {
        return s.way == SAVED_WAY && s.retry && layer->m_gameState.m_currentProgress < s.retry->until;
    }

    // Frees what a search holds, stopped or not.
    void discard() {
        releaseCells();
        // They point into the level.
        freeCheckpoints(Clock::duration::max());
        s = State{};
    }

    // Leaves the search. The level goes on in normal mode.
    void cleanUp(PlayLayer* layer, Outcome outcome) {
        log::info("solver {}: {} attempts, {} cells, {} ticks in {:.1f}s", outcome == Outcome::Solved ? "solved" : "stopped",
            s.attempts, s.cells.size(), s.ticks, secondsSince(s.started));
        lastOutcome = outcome;
        setHeld(layer, 0);
        s.active = false;
        if (outcome == Outcome::Solved) {
            releaseCells();
            s.level = nullptr;
        } else {
            saveWay(layer);
            s.stoppedReplaying = replayingSaved(layer);
            // The player may play on.
            s.lean = nullptr;
            s.stoppedAt = Clock::now();
        }
        layer->removeAllCheckpoints();
        restoreSettings();
        if (layer->m_isPracticeMode) {
            layer->togglePracticeMode(false);
        }
    }

    void playFound(PlayLayer* layer, std::vector<macro::Input> const& inputs) {
        cleanUp(layer, Outcome::Solved);
        if (auto saved = macro::save(layer->m_level, {.inputs = inputs, .seed = macro::SEED}); !saved) {
            bot::setStatus(saved.unwrapErr());
            lastOutcome = Outcome::GaveUp;
            return;
        }
        deleteSavedWays(layer);
        bot::play();
        bot::setStatus(fmt::format("Путь найден за {:.0f} с, попыток: {}. Бот проходит уровень.", s.searchSeconds, s.attempts));
    }

    // Tells where a replayed way first differs from the run that saved it.
    void compareWithSaved(PlayLayer* layer) {
        unsigned frame = layer->m_gameState.m_currentProgress;
        while (s.nextMark < s.marks.size() && s.marks[s.nextMark].frame <= frame) {
            auto const& mark = s.marks[s.nextMark++];
            auto position = layer->m_player1->m_position;
            if (mark.frame == frame && std::abs(position.x - mark.x) < 1 && std::abs(position.y - mark.y) < 1) {
                continue;
            }
            log::info("solver: the replay left the saved way at progress {} (now {}): {:.1f},{:.1f} instead of {:.1f},{:.1f}",
                mark.frame, frame, position.x, position.y, mark.x, mark.y);
            s.nextMark = s.marks.size();
        }
    }

    constexpr int STUCK_LOG_EVERY = 500;
    constexpr unsigned SETTLE_PROGRESS = 4;

    // Counts what ends the runs near the front once it stands still, and logs the most common causes.
    void logStuck(PlayLayer* layer) {
        int stuckFor = s.attempts - s.advancedAt;
        if (stuckFor <= classic::PATIENCE) {
            return;
        }
        if (layer->getCurrentPercent() >= s.best - 2) {
            auto position = layer->m_player1->m_position;
            ++s.stuckCauses[fmt::format("{} at {:.1f}% (x ~{}, y ~{})", s.died ? s.cause : "finished without coins",
                layer->getCurrentPercent(), static_cast<int>(position.x / 30) * 30, static_cast<int>(position.y / 30) * 30)];
        }
        if (stuckFor / STUCK_LOG_EVERY == s.stuckReported) {
            return;
        }
        s.stuckReported = stuckFor / STUCK_LOG_EVERY;
        std::vector<std::pair<int, std::string>> top;
        for (auto const& [cause, count] : s.stuckCauses) {
            top.emplace_back(count, cause);
        }
        std::ranges::sort(top, std::greater{});
        log::info("solver: stuck at {}% for {} attempts, {} different deaths near the front", s.best, stuckFor, top.size());
        for (size_t i = 0; i < std::min<size_t>(top.size(), 8); ++i) {
            log::info("solver:   {} x {}", top[i].first, top[i].second);
        }
        s.stuckCauses.clear();
    }

    // A death, the level end or a gate missed.
    void endRun(PlayLayer* layer) {
        bool success = s.finished && !s.died && hasAllCoins();
        if (s.phase == Phase::Search && !success && replayingSaved(layer)) {
            log::info("solver: the saved way ended early at {:.1f}% ({}), progress {} of {}, {} of {} inputs in, searching on",
                layer->getCurrentPercent(), s.cause, layer->m_gameState.m_currentProgress, s.retry->until, s.nextScripted,
                s.retry->script.size());
            dropSavedWay(layer);
        }
        if (s.phase == Phase::Search && !success) {
            layer->m_isPlatformer ? platformerRunEnded(layer) : logStuck(layer);
        }
        switch (s.phase) {
            case Phase::Search:
                if (success) {
                    startPolish(layer);
                } else {
                    layer->m_isPlatformer ? platformerRestart(layer) : restart(layer);
                }
                break;
            case Phase::Polish:
                if (success) {
                    acceptTrial(layer, UINT_MAX);
                } else {
                    rejectTrial(layer);
                }
                break;
            case Phase::Check:
            case Phase::Verify:
                if (success && s.phase == Phase::Check) {
                    s.phase = Phase::Verify;
                    replayFrom(layer, s.polished, 0);
                } else if (success) {
                    playFound(layer, s.polished);
                } else if (unsigned frame = layer->m_gameState.m_currentProgress; repair(frame)) {
                    log::info("solver: polished inputs failed at {:.0f}%, putting {} removals back", layer->getCurrentPercent(), s.repairBatch);
                    s.phase = Phase::Check;
                    replayFrom(layer, s.polished, 0);
                } else {
                    log::info("solver: even the found inputs failed from the start at {:.1f}% ({}), playing them anyway",
                        layer->getCurrentPercent(), s.cause);
                    playFound(layer, s.found);
                }
                break;
        }
    }

    // Settles for fewer coins with a fresh time limit, or gives up. Returns false if the search is over.
    bool checkTimeLimit(PlayLayer* layer) {
        if (s.phase != Phase::Search || s.options.timeLimit <= 0 || s.limitUsed < s.options.timeLimit) {
            return true;
        }
        if (relaxGoals()) {
            s.limitUsed = 0;
            return true;
        }
        // A resumed search gets the whole limit again.
        s.limitUsed = 0;
        cleanUp(layer, Outcome::GaveUp);
        bot::setStatus(fmt::format("Не нашёл путь за отведённое время. Лучший результат: {}%.", s.best));
        return false;
    }

    // Platformers have no percentage: the distance to the finish stands in for it.
    int currentPercent(PlayLayer* layer) {
        return layer->m_isPlatformer ? platformerPercent() : static_cast<int>(layer->getCurrentPercent());
    }

    void report(PlayLayer* layer) {
        int percent = currentPercent(layer);
        if (s.phase == Phase::Polish) {
            bot::setStatus(fmt::format("Путь найден за {:.0f} с. Убираю лишние нажатия: {}/{}", s.searchSeconds, s.pair,
                s.polished.size()));
            return;
        }
        if (s.phase == Phase::Check || s.phase == Phase::Verify) {
            bot::setStatus(fmt::format("Проверяю путь с начала: {}%", percent));
            return;
        }
        if (percent / 10 > s.best / 10) {
            log::info("solver reached {}% after {} attempts, {} cells", percent, s.attempts, s.cells.size());
        }
        s.best = std::max(s.best, percent);
        if (replayingSaved(layer)) {
            bot::setStatus(fmt::format("Повторяю найденный раньше путь: {}%", percent));
            return;
        }
        auto coins = s.coins ? fmt::format(", монет {}/{}", collectedCoins(), s.requiredCoins) : "";
        bot::setStatus(fmt::format("Ищу путь: {}% (лучший {}%){}, попыток: {}", percent, s.best, coins, s.attempts));
    }

    // Takes the level over for a search: no pause menu, no sound, practice mode without checkpoints.
    void takeOver(PlayLayer* layer) {
        bot::stop();
        if (auto* pause = CCScene::get()->getChildByType<PauseLayer>(0)) {
            pause->onResume(nullptr);
        }
        auto* engine = FMODAudioEngine::sharedEngine();
        s.musicVolume = engine->m_musicVolume;
        s.sfxVolume = engine->m_sfxVolume;
        engine->setBackgroundMusicVolume(0);
        engine->setEffectsVolume(0);
        // Waiting for the screen took a sixth of the search.
        auto* application = CCApplication::sharedApplication();
        s.verticalSync = application->getVerticalSyncEnabled();
        application->toggleVerticalSync(false);
        if (!layer->m_isPracticeMode) {
            layer->togglePracticeMode(true);
        }
        layer->removeAllCheckpoints();
    }
}

bool solver::active() {
    return s.active;
}

bool solver::verifying() {
    return s.active && s.phase == Phase::Verify;
}

solver::Outcome solver::outcome() {
    return s.active ? Outcome::Running : lastOutcome;
}

solver::Progress solver::progress() {
    if (!s.active) {
        return {};
    }
    return {
        .percent = currentPercent(PlayLayer::get()),
        .best = s.best,
        .attempts = s.attempts,
        .coins = s.coins ? collectedCoins() : 0,
        .requiredCoins = s.coins ? s.requiredCoins : 0,
        .seconds = secondsSince(s.started),
        .items = s.coins ? itemScore(PlayLayer::get()) : 0,
        .requiredItems = s.coins ? s.requiredItems : 0,
    };
}

void solver::start(Options options) {
    auto* layer = PlayLayer::get();
    if (!layer) {
        bot::setStatus("Сначала зайди в уровень.");
        return;
    }
    discard();
    int required = std::min(layer->m_level->m_coins, MAX_COINS);
    s = State{
        .active = true,
        .level = layer,
        .savedAt = Clock::now(),
        .options = options,
        .coins = options.coins && required > 0,
        .requiredCoins = required,
        // Gates assume the level is passed left to right.
        .portals = options.portals && !layer->m_isPlatformer,
        .started = Clock::now(),
    };
    takeOver(layer);
    restartFromStart(layer);
    // Coins and gates are measured from the level start, wherever the player has been before.
    findCoins(layer);
    s.requiredCoins = std::min(s.requiredCoins, static_cast<int>(s.coinObjects.size()));
    s.coins = s.coins && s.requiredCoins > 0;
    if (s.portals) {
        findGates(layer);
    }
    log::info("solver started on {} ({}): coins {} ({} of {} coin objects), {} portal gates",
        std::string(layer->m_level->m_levelName), layer->m_level->m_levelID.value(), s.coins, s.requiredCoins,
        s.coinObjects.size(), s.gates.size());
    // The way of an earlier search is replayed like a run to try again, which takes cells along it.
    if (auto const* way = options.fromSaved ? savedWay(layer, s.coins, s.portals) : nullptr) {
        log::info("solver: replaying the saved way to {}%, {} inputs", way->percent, way->inputs.size());
        s.retry = classic::Retry{.script = way->inputs, .until = way->reach, .end = way->reach / DECISION};
        s.way = SAVED_WAY;
        s.marks = way->marks;
        restoreConcessions(*way);
        // Once more: the check from the start, which paths are known to hold in, resets a level that has been reset
        // and made lean before.
        restartFromStart(layer);
    }
    // Measures from where the player stands, so only now that it is at the start.
    if (layer->m_isPlatformer) {
        startPlatformer(layer);
    }
    bot::setStatus("Ищу путь…");
}

void solver::recheck(std::vector<macro::Input> inputs) {
    // A search learns which portals have to be taken; these inputs know already.
    start({.portals = false, .fromSaved = false});
    if (!s.active) {
        return;
    }
    s.phase = Phase::Check;
    s.found = s.polished = std::move(inputs);
    replayFrom(PlayLayer::get(), s.polished, 0);
}

void solver::stop() {
    if (auto* layer = PlayLayer::get(); s.active && layer) {
        cleanUp(layer, Outcome::Stopped);
        bot::setStatus("Остановлено.");
    }
}

bool solver::canResume() {
    return !s.active && s.level && s.level == PlayLayer::get();
}

void solver::resume(int timeLimit) {
    if (!canResume()) {
        return;
    }
    auto* layer = PlayLayer::get();
    takeOver(layer);
    s.active = true;
    s.options.timeLimit = timeLimit;
    // The time stopped does not count.
    s.started += Clock::now() - s.stoppedAt;
    log::info("solver resumed after {} attempts, {} cells", s.attempts, s.cells.size());
    if (s.phase != Phase::Search) {
        resumePolish(layer);
    } else if (s.stoppedReplaying) {
        restartFromStart(layer);
        s.nextScripted = 0;
        s.nextMark = 0;
    } else if (layer->m_isPlatformer) {
        platformerRestart(layer);
    } else {
        restart(layer);
    }
    bot::setStatus("Ищу путь дальше…");
}

int solver::savedPercent(Options options) {
    auto* layer = PlayLayer::get();
    if (!layer) {
        return 0;
    }
    auto const* way = savedWay(layer, options.coins && layer->m_level->m_coins > 0, options.portals);
    return way ? way->percent : 0;
}

class $modify(SolverBaseLayer, GJBaseGameLayer) {
    // The same as for the playback, see bot.cpp.
    void resetActiveEnterEffects() {
        if (isSearching(this)) {
            macro::beginRun(this, macro::SEED);
        }
        GJBaseGameLayer::resetActiveEnterEffects();
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        if (isSearching(this) && !s.injecting) {
            return;
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    void processQueuedButtons(float dt, bool clearInputQueue) {
        if (isSearching(this)) {
            m_clickBetweenSteps = false;
            if (s.phase != Phase::Search) {
                auto held = s.held;
                while (s.next < s.replay.size() && s.replay[s.next].frame <= m_gameState.m_currentProgress) {
                    auto const& input = s.replay[s.next++];
                    held = macro::applyInput(held, input);
                    setHeld(this, held);
                }
            } else {
                // A saved way was found by other runs: their ticks need not end where the decisions of this one do,
                // so its inputs go in by the tick, as in the check from the start.
                if (s.retry && s.way == SAVED_WAY && m_gameState.m_currentProgress < s.retry->until) {
                    s.want = macro::applyDue(s.retry->script, s.nextScripted, m_gameState.m_currentProgress, s.want);
                }
                if (s.want != s.held) {
                    macro::appendChanges(s.inputs, m_gameState.m_currentProgress, s.held, s.want);
                    setHeld(this, s.want);
                }
            }
        }
        GJBaseGameLayer::processQueuedButtons(dt, clearInputQueue);
    }

    // Instead of one frame, simulate as many single ticks as fit into the frame budget.
    void update(float dt) {
        if (!isSearching(this)) {
            freeCheckpoints(FREE_BUDGET);
            GJBaseGameLayer::update(dt);
            return;
        }
        auto* layer = PlayLayer::get();
        s.limitUsed += dt;
        auto deadline = Clock::now() + FRAME_BUDGET;
        while (s.active && Clock::now() < deadline) {
            bool running = s.phase == Phase::Search
                    ? (layer->m_isPlatformer ? platformerBoundary(layer) : atBoundary(layer))
                : s.phase == Phase::Polish ? polishBoundary(layer) : true;
            if (s.phase == Phase::Verify && layer->m_isPlatformer) {
                platformerVerifyBoundary(layer);
            }
            if (!running) {
                continue;
            }
            if (s.phase == Phase::Search && replayingSaved(layer)) {
                compareWithSaved(layer);
            }
            GJBaseGameLayer::update(TICK);
            ++s.ticks;
            // For the first ticks after a respawn objects are not yet where area effects keep them, and the player would seem
            // to touch what is elsewhere.
            bool settled = layer->m_gameState.m_currentProgress > s.startedAt + SETTLE_PROGRESS;
            if (layer->m_isPlatformer) {
                platformerTouch(layer);
            } else if (s.coins && settled) {
                checkCoins(layer);
            }
            if (s.portals && settled) {
                checkGates(layer);
            }
            if (s.finished || s.died) {
                endRun(layer);
            }
        }
        if (s.active && checkTimeLimit(layer)) {
            if (secondsSince(s.savedAt) > SAVE_EVERY) {
                saveWay(layer);
            }
            report(layer);
        }
    }
};

class $modify(SolverPlayLayer, PlayLayer) {
    // Deciding what to draw takes a third of a tick on big levels, so the search leaves the level undrawn. Not even
    // single ticks can be drawn: enter effects would stay half done and shift objects. The final check runs drawn,
    // under the same conditions as the playback.
    void updateVisibility(float dt) {
        if (!s.active || s.phase == Phase::Verify) {
            PlayLayer::updateVisibility(dt);
        } else {
            // This finds out which part of the level is on the screen, which resets look at, and lists every object in it,
            // which only drawing does. Without sections there is nothing to list.
            auto sections = std::exchange(m_sections, {});
            preUpdateVisibility(dt);
            m_sections = std::move(sections);
        }
    }

    // Deaths only end the exploration: no explosion and no respawn delay.
    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (s.active && object != m_anticheatSpike) {
            s.died = true;
            s.cause = object ? fmt::format("object id {} type {} at {:.0f},{:.0f}", object->m_objectID,
                static_cast<int>(object->getType()), object->getPositionX(), object->getPositionY()) : "no object";
            return;
        }
        PlayLayer::destroyPlayer(player, object);
    }

    void playEndAnimationToPos(CCPoint position) {
        if (s.active) {
            s.finished = true;
            return;
        }
        PlayLayer::playEndAnimationToPos(position);
    }

    void levelComplete() {
        if (s.active) {
            s.finished = true;
            return;
        }
        PlayLayer::levelComplete();
    }

    void activatePlatformerEndTrigger(EndTriggerGameObject* object, std::vector<int> const& remapKeys) {
        if (s.active) {
            s.finished = true;
            return;
        }
        PlayLayer::activatePlatformerEndTrigger(object, remapKeys);
    }

    void playPlatformerEndAnimationToPos(CCPoint position, bool instant) {
        if (s.active) {
            s.finished = true;
            return;
        }
        PlayLayer::playPlatformerEndAnimationToPos(position, instant);
    }

    // Practice auto-checkpoints would end up in the array and be respawned at.
    void storeCheckpoint(CheckpointObject* checkpoint) {
        if (s.active) {
            return;
        }
        PlayLayer::storeCheckpoint(checkpoint);
    }

    // A new level: whatever a search kept belongs to one that is gone.
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        discard();
        forgetLevel();
        return PlayLayer::init(level, dontCreateObjects);
    }

    void startGame() {
        PlayLayer::startGame();
        readLevel(this);
    }

    // Checkpoints and cells point into this level.
    void onQuit() {
        if (s.active) {
            saveWay(this);
            restoreSettings();
            lastOutcome = Outcome::Stopped;
        }
        discard();
        PlayLayer::onQuit();
    }
};

class $modify(SolverPlayer, PlayerObject) {
    // Practice auto-checkpoints: storeCheckpoint is blocked during the search, so their diamonds
    // would stay in the level for good.
    void tryPlaceCheckpoint() {
        if (!s.active) {
            PlayerObject::tryPlaceCheckpoint();
        }
    }
};
