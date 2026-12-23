#include "queue_tab.hpp"
#include "gd_style.hpp"
#include "level_queue.hpp"

#include <Geode/Geode.hpp>
#include <imgui.h>

#include <algorithm>
#include <cmath>

using namespace geode::prelude;

namespace {
    constexpr int REWARD_LEVELS = 1000;
    constexpr float FIELD_WIDTH = 330;
    constexpr float BUTTON_WIDTH = 160;

    constexpr char const* MODES[] = {"Авто-уровни (проходят себя сами)", "Обычные (путь ищет бот)"};
    constexpr char const* DIFFICULTIES[] = {"Любая", "Easy", "Normal", "Hard", "Harder", "Insane", "Demon"};
    constexpr char const* LENGTHS[] = {"Сначала короткие", "Любая", "Tiny", "Short", "Medium", "Long", "XL", "Платформер"};

    template <class Enum, int N>
    void combo(char const* label, Enum& value, char const* const (&names)[N], int count = N) {
        int index = std::min(static_cast<int>(value), count - 1);
        ImGui::SetNextItemWidth(FIELD_WIDTH);
        ImGui::Combo(label, &index, names, count);
        value = static_cast<Enum>(index);
    }

    void drawSettings(queue::Settings& settings) {
        auto& filter = settings.filter;
        bool solve = filter.mode == queue::Mode::Solve;
        combo("Режим", filter.mode, MODES);
        if (solve) {
            combo("Сложность", filter.difficulty, DIFFICULTIES);
        }
        // Auto platformers do not exist: somebody has to walk.
        combo("Длина", filter.length, LENGTHS, solve ? IM_ARRAYSIZE(LENGTHS) : IM_ARRAYSIZE(LENGTHS) - 1);
        if (!solve) {
            ImGui::Checkbox("Если авто-уровни кончатся, брать лёгкие и проходить ботом", &filter.easyAfterAuto);
        }
        ImGui::SetNextItemWidth(FIELD_WIDTH);
        ImGui::InputInt("Сколько уровней пройти", &settings.goal, 10, 100);
        settings.goal = std::clamp(settings.goal, 1, 100000);
        if (solve) {
            int minutes = settings.timeLimit / 60;
            ImGui::SetNextItemWidth(FIELD_WIDTH);
            ImGui::InputInt("Минут на поиск в уровне", &minutes);
            settings.timeLimit = std::clamp(minutes, 1, 600) * 60;
            ImGui::Checkbox("Собирать все монетки##queue", &settings.coins);
        }
    }

    void drawButtons(queue::Settings const& settings) {
        auto const& save = level_queue::state().save();
        ImVec2 size{BUTTON_WIDTH, gd_style::BIG_HEIGHT};
        if (level_queue::state().running()) {
            if (gd_style::button("Пауза", size)) {
                level_queue::pause();
            }
            ImGui::SameLine();
            if (gd_style::button("Стоп", size, gd_style::Tint::Red)) {
                level_queue::stop();
            }
            return;
        }
        bool paused = save.status == queue::Status::Paused;
        if (paused || (save.completed > 0 && save.completed < settings.goal)) {
            if (gd_style::button("Продолжить", size)) {
                level_queue::resume(settings);
            }
            ImGui::SameLine();
        }
        if (paused) {
            if (gd_style::button("Стоп", size, gd_style::Tint::Red)) {
                level_queue::stop();
            }
        } else if (gd_style::button(save.completed > 0 ? "Начать с нуля" : "Старт", size)) {
            level_queue::start(settings);
        }
    }

    std::string stepText() {
        auto const& queue = level_queue::state();
        auto name = queue.current() ? queue.current()->name : "";
        if (queue.blocked()) {
            return "Жду, пока ты выйдешь из своего уровня или редактора.";
        }
        switch (queue.step()) {
            case queue::Step::Leave: return "Выхожу из уровня…";
            case queue::Step::Search: return "Ищу уровни…";
            case queue::Step::Download: return fmt::format("Скачиваю: {}", name);
            case queue::Step::Ready: return fmt::format("Дальше: {}", name);
            case queue::Step::Open: return fmt::format("Открываю: {}", name);
            case queue::Step::Play:
                return fmt::format("{}: {}", queue.current()->plan == queue::Plan::Solve ? "Проходит бот" : "Сейчас идёт", name);
            case queue::Step::Choose: break;
        }
        int wait = static_cast<int>(std::ceil(queue.secondsToRequest()));
        return queue.failures() > 0 ? fmt::format("Сервер не ответил, попробую ещё раз через {} с.", wait)
            : fmt::format("Следующий запрос к серверу через {} с.", wait);
    }

    void drawProgress() {
        auto const& queue = level_queue::state();
        auto const& save = queue.save();
        int goal = save.settings.goal;
        gd_style::progress(static_cast<float>(save.completed) / static_cast<float>(std::max(goal, 1)),
            fmt::format("Пройдено {} из {}", save.completed, goal).c_str());
        int total = level_queue::completedInGame();
        ImGui::Text("Игра засчитала онлайн-уровней: %d", total);
        if (total < REWARD_LEVELS) {
            ImGui::SameLine();
            ImGui::TextDisabled("(до награды за %d осталось %d)", REWARD_LEVELS, REWARD_LEVELS - total);
        }
        if (queue.running()) {
            ImGui::TextWrapped("%s", stepText().c_str());
        } else if (!save.message.empty()) {
            ImGui::TextWrapped("%s", save.message.c_str());
        }
    }

    void drawRecent() {
        auto const& save = level_queue::state().save();
        if (save.recent.empty()) {
            return;
        }
        ImGui::Spacing();
        ImGui::TextUnformatted("Последние уровни");
        ImGui::BeginChild("recent", {0, 0}, ImGuiChildFlags_Borders);
        for (auto const& entry : save.recent) {
            ImGui::TextColored(entry.completed ? ImVec4{.45f, 1, .45f, 1} : ImVec4{1, .6f, .5f, 1}, "%s",
                entry.completed ? "Пройден" : "Пропущен");
            ImGui::SameLine(110);
            ImGui::TextWrapped("%s", entry.note.empty() ? entry.name.c_str() : fmt::format("{}: {}", entry.name, entry.note).c_str());
        }
        ImGui::EndChild();
    }
}

void queue_tab::draw() {
    static queue::Settings settings = level_queue::state().save().settings;
    bool running = level_queue::state().running();
    if (running) {
        settings = level_queue::state().save().settings;
    }
    ImGui::BeginDisabled(running);
    drawSettings(settings);
    ImGui::EndDisabled();
    ImGui::Spacing();
    drawButtons(settings);
    ImGui::Spacing();
    drawProgress();
    drawRecent();
}
