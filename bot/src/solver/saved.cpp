#include "saved.hpp"
#include "goals.hpp"

#include <asp/fs/fs.hpp>

using namespace geode::prelude;

namespace solver::detail {
    namespace {
        // What was read for the current level, by whether the search collects coins: the tab asks every frame.
        struct Cache {
            std::optional<uint64_t> level;
            std::array<std::optional<std::optional<saved_way::Way>>, 2> files;
        };

        Cache cache;

        asp::fs::Path waysDir() {
            return Mod::get()->getSaveDir() / "ways";
        }

        asp::fs::Path wayPath(PlayLayer* layer, bool coins) {
            return waysDir() / fmt::format("{}{}.txt", macro::levelKey(layer->m_level), coins ? "-coins" : "");
        }

        std::optional<saved_way::Way> const& fileOf(PlayLayer* layer, bool coins) {
            auto& file = cache.files[coins];
            if (!file) {
                auto text = asp::fs::readToString(wayPath(layer, coins));
                file = text ? saved_way::parse(text.unwrap()) : std::nullopt;
                if (text && !*file) {
                    log::warn("solver: the saved way of this level is damaged");
                }
            }
            return *file;
        }

        // Where the player was at each cell on the way to `node`.
        std::vector<saved_way::Mark> marksTo(int node) {
            std::vector<saved_way::Mark> marks;
            for (int n : classic::chain(s.nodes, node)) {
                auto const& position = s.cells.at(s.nodes[n].cell).player1.m_position;
                marks.push_back({s.nodes[n].frame, position.x, position.y});
            }
            return marks;
        }

        // The way to the cell that got furthest with the most coins, or the finished one.
        saved_way::Way bestWay(PlayLayer* layer) {
            saved_way::Way way{.level = *cache.level, .coins = s.coins, .portals = s.portals};
            noteConcessions(way);
            if (s.phase != Phase::Search) {
                way.collected = s.coins ? s.requiredCoins : 0;
                way.reach = s.foundFrame;
                way.percent = 100;
                way.inputs = s.found;
                way.marks = marksTo(s.parent);
                return way;
            }
            Cell const* best = nullptr;
            for (auto const& [key, cell] : s.cells) {
                if (!best || std::pair(cell.coinCount(), s.nodes[cell.node].frame) >
                        std::pair(best->coinCount(), s.nodes[best->node].frame)) {
                    best = &cell;
                }
            }
            if (best) {
                way.collected = best->coinCount();
                way.reach = s.nodes[best->node].frame;
                way.percent = std::clamp(static_cast<int>(100 * best->position.x / layer->m_levelLength), 1, 99);
                way.inputs = classic::inputsTo(s.nodes, best->node);
                way.marks = marksTo(best->node);
            }
            return way;
        }
    }

    saved_way::Way const* savedWay(PlayLayer* layer, bool coins, bool portals) {
        if (layer->m_isPlatformer || !cache.level) {
            return nullptr;
        }
        auto const& file = fileOf(layer, coins);
        return file && saved_way::fits(*file, *cache.level, coins, portals) ? &*file : nullptr;
    }

    void saveWay(PlayLayer* layer) {
        s.savedAt = Clock::now();
        if (layer->m_isPlatformer || !cache.level) {
            return;
        }
        auto way = bestWay(layer);
        auto const* old = savedWay(layer, way.coins, way.portals);
        if (way.reach == 0 || (old && !saved_way::beats(way, *old))) {
            return;
        }
        auto path = wayPath(layer, way.coins);
        auto temporary = path;
        temporary += ".tmp";
        auto written = asp::fs::createDirAll(waysDir());
        if (written) {
            written = asp::fs::write(temporary, saved_way::serialize(way));
        }
        if (written) {
            written = asp::fs::rename(temporary, path);
        }
        if (!written) {
            log::error("solver: cannot save the way: {}", written.unwrapErr());
            return;
        }
        log::info("solver: saved the way to {}%, {} inputs", way.percent, way.inputs.size());
        cache.files[way.coins] = std::move(way);
    }

    void dropSavedWay(PlayLayer* layer) {
        auto path = wayPath(layer, s.coins);
        auto failed = path;
        failed += ".failed";
        if (auto moved = asp::fs::rename(path, failed); !moved) {
            log::warn("solver: cannot set the saved way aside: {}", moved.unwrapErr());
            (void)asp::fs::removeFile(path);
        }
        cache.files[s.coins].reset();
    }

    void deleteSavedWays(PlayLayer* layer) {
        // A run with all coins beats the level without them too.
        for (bool coins : {false, s.coins}) {
            (void)asp::fs::removeFile(wayPath(layer, coins));
            cache.files[coins].reset();
        }
    }

    void forgetLevel() {
        cache = {};
    }

    // Where every object of the level starts, in any order.
    void readLevel(PlayLayer* layer) {
        uint64_t sum = 0;
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            if (object == layer->m_anticheatSpike) {
                continue;
            }
            uint64_t hash = 0;
            mix(hash, object->m_objectID);
            mix(hash, static_cast<int64_t>(object->m_startPosition.x * 10));
            mix(hash, static_cast<int64_t>(object->m_startPosition.y * 10));
            sum += hash;
        }
        cache.level = sum;
        log::info("solver: level fingerprint {:016x}", sum);
    }
}
