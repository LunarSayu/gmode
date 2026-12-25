#include "bot.hpp"
#include "level_queue.hpp"
#include "solver.hpp"

#include <Geode/modify/AppDelegate.hpp>

using namespace geode::prelude;

namespace {
    bool untold = false;
}

// The game stops altogether while its window is minimized. The bot goes on, so the game is not told.
class $modify(AppDelegate) {
    void applicationDidEnterBackground() {
        untold = solver::active() || bot::mode() == bot::Mode::Playing || level_queue::state().running();
        if (!untold) {
            AppDelegate::applicationDidEnterBackground();
        }
    }

    void applicationWillEnterForeground() {
        if (!std::exchange(untold, false)) {
            AppDelegate::applicationWillEnterForeground();
        }
    }
};
