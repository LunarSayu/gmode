#pragma once

#include "core/queue_machine.hpp"

#include <functional>
#include <optional>
#include <vector>

// Online search and download through the game's own GameLevelManager. One request at a time.
namespace level_search {
    struct Page {
        std::vector<queue::Level> levels;
        // How many levels match the search, -1 if unknown.
        int total = -1;
    };

    // `answered` tells a server that has nothing from a dead connection. The callbacks may never be called at all
    // if the reply is lost; the next request replaces them.
    void search(queue::Search const& search, int page, std::function<void(std::optional<Page>, bool answered)> done);
    void download(int id, std::function<void(bool success, bool answered)> done);
}
