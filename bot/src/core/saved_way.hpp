#pragma once

#include "input.hpp"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The best way a search found through a level, kept as text for the next search of it.
namespace saved_way {
    inline constexpr std::string_view HEADER = "gmode-way 2";

    // Where the player was at some progress of the way, to tell where a replay leaves it.
    struct Mark {
        unsigned frame = 0;
        float x = 0;
        float y = 0;

        bool operator==(Mark const&) const = default;
    };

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

    // The header, a line of fields, then a line per input and per mark.
    inline std::string serialize(Way const& way) {
        std::string text(HEADER);
        auto line = [&](auto... values) {
            char separator = '\n';
            ((text += separator, text += std::to_string(values), separator = ' '), ...);
        };
        line(way.level, int(way.coins), int(way.portals), way.collected, way.reach, way.percent, way.inputs.size(), way.marks.size());
        for (auto const& input : way.inputs) {
            line(input.frame, input.button, int(input.player2), int(input.down));
        }
        for (auto const& mark : way.marks) {
            line(mark.frame, mark.x, mark.y);
        }
        text += '\n';
        return text;
    }

    // Nothing for a damaged or cut off file.
    inline std::optional<Way> parse(std::string_view text) {
        if (!text.starts_with(HEADER)) {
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
        // The last line ends with a newline, or its last number may be cut short.
        if (!good || !text.ends_with('\n')) {
            return std::nullopt;
        }
        return way;
    }
}
