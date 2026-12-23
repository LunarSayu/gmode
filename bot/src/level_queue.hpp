#pragma once

#include "core/queue_machine.hpp"

// Searches, downloads and completes online levels one after another. Every completion is a real one: the level
// runs at normal speed until the game itself completes it.
namespace level_queue {
    queue::Queue const& state();

    // Both wait until the user leaves a level of their own or the editor.
    void start(queue::Settings settings);
    void resume(queue::Settings settings);
    // Both stop the bot too if it plays a level of the queue.
    void pause();
    void stop();

    // Online levels completed in normal mode, by the game's own statistics.
    int completedInGame();
}
