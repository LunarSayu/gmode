#pragma once

#include "input.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The best way a search found through a level, kept as text for the next search of it.
namespace saved_way {
    inline constexpr std::string_view HEADER = "gmode-way 3";
    // Without what the search had given up on.
    inline constexpr std::string_view OLD_HEADER = "gmode-way 2";

    // Where the player was at some progress of the way, to tell where a replay leaves it.
    struct Mark {
        unsigned frame = 0;
        float x = 0;
        float y = 0;

        bool operator==(Mark const&) const = default;
    };

    // Where an object starts, which names it from one start of the game to the next.
    struct Point {
        float x = 0;
        float y = 0;

        bool operator==(Point const&) const = default;
    };

    inline bool contains(std::vector<Point> const& points, float x, float y) {
        return std::ranges::any_of(points, [&](Point const& p) { return std::abs(p.x - x) < 0.5f && std::abs(p.y - y) < 0.5f; });
    }

    struct Way {
        // Fingerprint of the level: a way holds only for the objects it was found on.
        uint64_t level = 0;
        // The options of the search that found it.
        bool coins = false;
        bool portals = false;
        // Coins collected on the way, and the progress of the playback where it ends.
        int collected = 0;
        unsigned reach = 0;
        int percent = 0;
        std::vector<macro::Input> inputs;
        std::vector<Mark> marks;
        // What the search had learned and a replay needs: how many coins it had settled for (-1 is not known), the
        // portals of the gates it had dropped, and the coins that could be passed without ending a run.
        int required = -1;
        std::vector<Point> droppedPortals;
        std::vector<Point> passableCoins;

        bool operator==(Way const&) const = default;
    };

    // Whether a search of this level with these options can start from the way. One found without keeping to the
    // portals may skip one, which a search that keeps to them must not.
    inline bool fits(Way const& way, uint64_t level, bool coins, bool portals) {
        return way.level == level && way.coins == coins && (way.portals || !portals);
    }

    // More coins beat a longer way.
    inline bool beats(Way const& way, Way const& other) {
        return way.collected != other.collected ? way.collected > other.collected : way.reach > other.reach;
    }

    // The header, a line of fields, then a line per input, mark, portal and coin.
    inline std::string serialize(Way const& way) {
        std::string text(HEADER);
        auto line = [&](auto... values) {
            char separator = '\n';
            ((text += separator, text += std::to_string(values), separator = ' '), ...);
        };
        line(way.level, int(way.coins), int(way.portals), way.collected, way.reach, way.percent, way.inputs.size(), way.marks.size(),
            way.required, way.droppedPortals.size(), way.passableCoins.size());
        for (auto const& input : way.inputs) {
            line(input.frame, input.button, int(input.player2), int(input.down));
        }
        for (auto const& mark : way.marks) {
            line(mark.frame, mark.x, mark.y);
        }
        for (auto const* points : {&way.droppedPortals, &way.passableCoins}) {
            for (auto const& point : *points) {
                line(point.x, point.y);
            }
        }
        text += '\n';
        return text;
    }

    // Nothing for a damaged or cut off file.
    inline std::optional<Way> parse(std::string_view text) {
        bool old = text.starts_with(OLD_HEADER);
        if (!old && !text.starts_with(HEADER)) {
            return std::nullopt;
        }
        text.remove_prefix(HEADER.size());
        bool good = true;
        auto read = [&](auto& value) {
            while (!text.empty() && (text.front() == ' ' || text.front() == '\n' || text.front() == '\r')) {
                text.remove_prefix(1);
            }
            auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            good = good && error == std::errc{};
            text.remove_prefix(end - text.data());
        };
        auto readFlag = [&](bool& flag) {
            int value = 0;
            read(value);
            flag = value != 0;
        };
        Way way;
        size_t count = 0;
        size_t markCount = 0;
        read(way.level);
        readFlag(way.coins);
        readFlag(way.portals);
        read(way.collected);
        read(way.reach);
        read(way.percent);
        read(count);
        read(markCount);
        size_t portalCount = 0;
        size_t coinCount = 0;
        if (!old) {
            read(way.required);
            read(portalCount);
            read(coinCount);
        }
        for (size_t i = 0; good && i < count; ++i) {
            macro::Input input;
            read(input.frame);
            read(input.button);
            readFlag(input.player2);
            readFlag(input.down);
            way.inputs.push_back(input);
        }
        for (size_t i = 0; good && i < markCount; ++i) {
            Mark mark;
            read(mark.frame);
            read(mark.x);
            read(mark.y);
            way.marks.push_back(mark);
        }
        auto readPoints = [&](std::vector<Point>& points, size_t size) {
            for (size_t i = 0; good && i < size; ++i) {
                Point point;
                read(point.x);
                read(point.y);
                points.push_back(point);
            }
        };
        readPoints(way.droppedPortals, portalCount);
        readPoints(way.passableCoins, coinCount);
        // The last line ends with a newline, or its last number may be cut short.
        if (!good || !text.ends_with('\n')) {
            return std::nullopt;
        }
        return way;
    }
}
