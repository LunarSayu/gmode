#include "bot.hpp"
#include "core/buttons.hpp"
#include "macro.hpp"
#include "practice_fix.hpp"
#include "solver.hpp"

#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>

#include <Psapi.h>

using namespace geode::prelude;
using bot::Mode;

namespace {
    constexpr float TICK = 1.f / 240.f;
    // After a hitch the level goes on slower instead of catching up.
    constexpr float MAX_FRAME = 0.1f;

    // How often a playback notes the frame rate and the memory: both have broken one before.
    constexpr float NOTE_EVERY = 10;

    struct State {
        Mode mode = Mode::Idle;
        macro::Macro macro;
        size_t next = 0;
        // Playback time not simulated yet.
        float time = 0;
        // Seconds and frames since the last note.
        float noteTime = 0;
        int noteFrames = 0;
        bool injecting = false;
        std::string status;
    };

    State s;

    bool isActive(GJBaseGameLayer* layer) {
        return s.mode != Mode::Idle && layer == PlayLayer::get();
    }

    void notePerformance(float dt, unsigned progress) {
        s.noteTime += dt;
        ++s.noteFrames;
        if (s.noteTime < NOTE_EVERY) {
            return;
        }
        PROCESS_MEMORY_COUNTERS_EX memory{};
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
        log::info("playback at progress {}: {:.0f} frames per second, {} MB of memory", progress, s.noteFrames / s.noteTime,
            memory.PrivateUsage >> 20);
        s.noteTime = 0;
        s.noteFrames = 0;
    }

    PlayLayer* levelOrComplain() {
        auto* level = PlayLayer::get();
        if (!level) {
            s.status = "Сначала зайди в уровень.";
        } else if (level->m_isPracticeMode) {
            s.status = "Выключи режим практики: бот работает только в обычном.";
            return nullptr;
        }
        return level;
    }
}

Mode bot::mode() {
    return s.mode;
}

std::string const& bot::status() {
    return s.status;
}

void bot::setStatus(std::string text) {
    s.status = std::move(text);
}

void bot::record() {
    auto* level = levelOrComplain();
    if (!level) {
        return;
    }
    s.macro = {.seed = macro::SEED};
    s.mode = Mode::Recording;
    s.status = "Запись: пройди уровень до конца. Смерть начинает запись заново.";
    level->resetLevelFromStart();
}

void bot::play() {
    auto* level = levelOrComplain();
    if (!level) {
        return;
    }
    auto loaded = macro::load(level->m_level);
    if (!loaded) {
        s.status = loaded.unwrapErr();
        return;
    }
    s.macro = std::move(loaded).unwrap();
    s.mode = Mode::Playing;
    s.time = 0;
    s.noteTime = 0;
    s.noteFrames = 0;
    s.status = fmt::format("Воспроизведение: {} нажатий.", s.macro.inputs.size());
    level->resetLevelFromStart();
}

void bot::stop() {
    auto* level = PlayLayer::get();
    bool playing = s.mode == Mode::Playing;
    s.mode = Mode::Idle;
    // A platformer would go on running with the buttons the playback left held.
    if (playing && level && level->m_isPlatformer) {
        for (auto const& button : buttons::ALL) {
            level->handleButton(false, button.id, !button.player2);
        }
    }
    s.status = "Остановлено.";
}

class $modify(BotBaseLayer, GJBaseGameLayer) {
    // resetLevel seeds the random numbers from the clock and then calls this, before it resets the objects and fires the
    // first triggers.
    void resetActiveEnterEffects() {
        if (isActive(this)) {
            macro::beginRun(this, s.macro.seed);
        }
        GJBaseGameLayer::resetActiveEnterEffects();
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        if (!isActive(this)) {
            GJBaseGameLayer::handleButton(down, button, isPlayer1);
            return;
        }
        if (s.mode == Mode::Playing && !s.injecting) {
            return;
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
        if (s.mode == Mode::Recording) {
            s.macro.inputs.push_back({m_gameState.m_currentProgress, button, !isPlayer1, down});
        }
    }

    // The solver checks its paths one tick per update. More ticks at once, as at 60 fps, let the camera and
    // triggers lag behind the player, and some paths fail then.
    void update(float dt) {
        if (!isActive(this) || s.mode != Mode::Playing) {
            GJBaseGameLayer::update(dt);
            return;
        }
        notePerformance(dt, m_gameState.m_currentProgress);
        s.time += std::min(dt, MAX_FRAME);
        while (s.time >= TICK && isActive(this)) {
            s.time -= TICK;
            GJBaseGameLayer::update(TICK);
        }
    }

    // Inputs are recorded inside this call, so replaying them here lands on the same tick.
    void processQueuedButtons(float dt, bool clearInputQueue) {
        if (isActive(this)) {
            // Clicks between ticks depend on frame timing and would not replay exactly.
            m_clickBetweenSteps = false;
            if (s.mode == Mode::Playing) {
                s.injecting = true;
                auto const& inputs = s.macro.inputs;
                while (s.next < inputs.size() && inputs[s.next].frame <= m_gameState.m_currentProgress) {
                    auto const& input = inputs[s.next++];
                    this->handleButton(input.down, input.button, !input.player2);
                }
                s.injecting = false;
            }
        }
        GJBaseGameLayer::processQueuedButtons(dt, clearInputQueue);
    }
};

class $modify(BotPlayLayer, PlayLayer) {
    // What the first reset of a level left behind, before anything was played.
    struct Fresh {
        std::array<practice_fix::Snapshot, 2> players;
        double totalTime;
    };

    struct Fields {
        std::optional<Fresh> fresh;
    };

    // Under the bot every run starts as the first one does. By itself a reset keeps much of what the last attempt did to
    // the players, like slopes, jumps and where they were a tick ago, and a clock that runs on over all attempts. The
    // game asks that clock whether, say, 0.05 s have passed since a landing. That is exactly 12 ticks, so rounding
    // decides, and it falls differently with every start time.
    void resetLevel() {
        bool underBot = s.mode != Mode::Idle || solver::active();
        // A platformer respawns at its own checkpoints, but a macro only holds from the level start.
        if (s.mode != Mode::Idle && m_isPlatformer) {
            removeAllCheckpoints();
        }
        if (underBot) {
            // As resetLevelFromStart does. Otherwise the camera would start further left.
            m_freezeStartCamera = true;
        }
        PlayLayer::resetLevel();
        auto& fresh = m_fields->fresh;
        if (!fresh) {
            fresh = Fresh{{practice_fix::capture(m_player1), practice_fix::capture(m_player2)}, m_gameState.m_totalTime};
        } else if (underBot && m_checkpointArray->count() == 0) {
            practice_fix::apply(m_player1, fresh->players[0]);
            practice_fix::apply(m_player2, fresh->players[1]);
            m_gameState.m_totalTime = fresh->totalTime;
        }
        if (s.mode == Mode::Recording) {
            s.macro.inputs.clear();
        }
        s.next = 0;
    }

    void levelComplete() {
        PlayLayer::levelComplete();
        if (s.mode == Mode::Recording) {
            auto saved = macro::save(m_level, s.macro);
            s.status = saved ? fmt::format("Макрос сохранён: {} нажатий.", s.macro.inputs.size()) : saved.unwrapErr();
        } else if (s.mode == Mode::Playing) {
            s.status = "Макрос прошёл уровень.";
            log::info("playback completed the level");
        }
        s.mode = Mode::Idle;
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        PlayLayer::destroyPlayer(player, object);
        // GD "kills" the player with an anticheat spike on start; that is not a real death.
        if (s.mode == Mode::Playing && object != m_anticheatSpike && m_playerDied) {
            s.mode = Mode::Idle;
            s.status = m_isPlatformer ? std::string("Макрос разбился.")
                : fmt::format("Макрос разбился на {}%.", static_cast<int>(getCurrentPercent()));
            log::info("playback died at {}%, x {:.0f} y {:.0f}, progress {}, by object {}", getCurrentPercent(),
                player->m_position.x, player->m_position.y, m_gameState.m_currentProgress, object ? object->m_objectID : 0);
        }
    }

    void onQuit() {
        s.mode = Mode::Idle;
        PlayLayer::onQuit();
    }
};

class $modify(BotPlayer, PlayerObject) {
    // After a dash the player takes over the rotation of its icon, which spins by the time between frames instead of the
    // time in the level. Whether the player touches a rotated portal, orb or spike depends on that rotation, so the same
    // presses could end differently. This puts the icon where level time would have turned it.
    void stopDashing() {
        if (m_isDashing && m_gameLayer && (isActive(m_gameLayer) || solver::active())) {
            constexpr double DEGREES_PER_SECOND = 288 / 0.3;
            // m_totalTime runs on over all attempts, so the last digits of the difference vary.
            double seconds = std::round((m_totalTime - m_dashStartTime) * 1e6) / 1e6;
            double degrees = DEGREES_PER_SECOND * m_gravityMod * seconds;
            m_iconSprite->setRotation(static_cast<float>(m_isUpsideDown == m_isSideways ? degrees : -degrees));
        }
        PlayerObject::stopDashing();
    }
};
