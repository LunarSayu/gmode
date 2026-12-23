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

    // The callbacks get nothing or false when the game reports a failure. They may never be called at all
    // if the reply is lost; the next request replaces them.
    void search(queue::Filter const& filter, int stage, int page, std::function<void(std::optional<Page>)> done);
    void download(int id, std::function<void(bool)> done);
}
