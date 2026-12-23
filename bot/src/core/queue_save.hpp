#pragma once

#include "queue_machine.hpp"

#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// The queue as text: one "key<tab>value" per line, so that a damaged line costs only itself.
namespace queue {
    inline constexpr std::string_view SAVE_HEADER = "gmode-queue 2";
    // Its skipped levels had no second chance with the bot, and its stages meant other searches.
    inline constexpr std::string_view OLD_HEADER = "gmode-queue 1";

    inline std::string serialize(Save const& save) {
        std::string text(SAVE_HEADER);
        auto line = [&](std::string_view key, auto const&... values) {
            text += '\n';
            text += key;
            auto add = [&](auto const& value) {
                text += '\t';
                if constexpr (std::is_integral_v<std::decay_t<decltype(value)>>) {
                    text += std::to_string(value);
                } else {
                    for (char c : value) {
                        text += c == '\t' || c == '\n' || c == '\r' ? ' ' : c;
                    }
                }
            };
            (add(values), ...);
        };
        line("mode", static_cast<int>(save.settings.filter.mode));
        line("difficulty", static_cast<int>(save.settings.filter.difficulty));
        line("length", static_cast<int>(save.settings.filter.length));
        line("easy", static_cast<int>(save.settings.filter.easyAfterAuto));
        line("goal", save.settings.goal);
        line("limit", save.settings.timeLimit);
        line("coins", static_cast<int>(save.settings.coins));
        line("status", static_cast<int>(save.status));
        line("message", save.message);
        line("completed", save.completed);
        line("stage", save.stage);
        line("page", save.page);
        for (int id : save.skipped) {
            line("skip", id);
        }
        for (auto const& entry : save.recent) {
            line("recent", entry.id, static_cast<int>(entry.completed), entry.name, entry.note);
        }
        text += '\n';
        return text;
    }

    inline std::optional<Save> parse(std::string_view text) {
        auto split = [](std::string_view from, char separator) {
            std::vector<std::string_view> parts;
            while (true) {
                auto at = from.find(separator);
                parts.push_back(from.substr(0, at));
                if (at == std::string_view::npos) {
                    return parts;
                }
                from.remove_prefix(at + 1);
            }
        };
        auto lines = split(text, '\n');
        bool old = lines[0] == OLD_HEADER;
        if (!old && lines[0] != SAVE_HEADER) {
            return std::nullopt;
        }
        Save save;
        for (auto line : lines) {
            auto parts = split(line, '\t');
            if (parts.size() < 2) {
                continue;
            }
            auto key = parts[0];
            if (key == "message") {
                save.message = parts[1];
                continue;
            }
            int number = 0;
            if (auto end = parts[1].data() + parts[1].size(); std::from_chars(parts[1].data(), end, number).ptr != end || number < 0) {
                continue;
            }
            auto setEnum = [&](auto& value, auto last) {
                if (number <= static_cast<int>(last)) {
                    value = static_cast<std::decay_t<decltype(value)>>(number);
                }
            };
            if (key == "mode") {
                setEnum(save.settings.filter.mode, Mode::Solve);
            } else if (key == "difficulty") {
                setEnum(save.settings.filter.difficulty, Difficulty::Demon);
            } else if (key == "length") {
                setEnum(save.settings.filter.length, Length::Platformer);
            } else if (key == "easy") {
                save.settings.filter.easyAfterAuto = number != 0;
            } else if (key == "goal") {
                save.settings.goal = number;
            } else if (key == "limit") {
                save.settings.timeLimit = number;
            } else if (key == "coins") {
                save.settings.coins = number != 0;
            } else if (key == "status") {
                setEnum(save.status, Status::Finished);
            } else if (key == "completed") {
                save.completed = number;
            } else if (key == "stage") {
                save.stage = number;
            } else if (key == "page") {
                save.page = number;
            } else if (key == "skip") {
                save.skipped.insert(number);
            } else if (key == "recent" && parts.size() == 5) {
                save.recent.push_back({number, std::string(parts[3]), parts[2] == "1", std::string(parts[4])});
            }
        }
        if (old) {
            save.skipped.clear();
            save.stage = 0;
            save.page = 0;
        }
        if (save.stage >= stageCount(save.settings.filter)) {
            save.stage = 0;
        }
        return save;
    }
}
