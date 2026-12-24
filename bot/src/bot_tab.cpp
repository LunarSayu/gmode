#include "bot_tab.hpp"
#include "bot.hpp"
#include "gd_style.hpp"
#include "level_queue.hpp"
#include "macro.hpp"
#include "solver.hpp"

#include <Geode/Geode.hpp>
#include <imgui.h>

#include <algorithm>

using namespace geode::prelude;

namespace {
    solver::Options options;

    void drawOptions() {
        ImGui::Checkbox("Собирать все монетки", &options.coins);
        ImGui::Checkbox("Не пропускать порталы", &options.portals);
        int minutes = options.timeLimit / 60;
        ImGui::SetNextItemWidth(160);
        ImGui::InputInt("Минут на поиск (0 - без ограничения)", &minutes);
        options.timeLimit = std::clamp(minutes, 0, 600) * 60;
    }

    // Starting over, and going on: a stopped search in this level, or else the way saved by an earlier one.
    void drawStart(bool enabled) {
        bool resumable = solver::canResume();
        int saved = solver::savedPercent(options);
        ImGui::BeginDisabled(!enabled);
        if (gd_style::button(resumable ? "Продолжить поиск" : "Пройти сам", {160, gd_style::BIG_HEIGHT})) {
            resumable ? solver::resume(options.timeLimit) : solver::start(options);
        }
        ImGui::SameLine();
        if (gd_style::button("Записать", {160, gd_style::BIG_HEIGHT})) {
            bot::record();
        }
        ImGui::SameLine();
        if (gd_style::button("Воспроизвести", {160, gd_style::BIG_HEIGHT})) {
            bot::play();
        }
        if (resumable || saved > 0) {
            if (resumable) {
                ImGui::TextWrapped("Поиск остановлен. Продолжить можно, пока ты не вышел из уровня; галочки берутся прежние.");
            } else {
                ImGui::Text("Есть найденный раньше путь до %d%%, бот начнёт с него.", saved);
            }
            if (gd_style::button("Искать с нуля", {160, gd_style::BIG_HEIGHT})) {
                auto fresh = options;
                fresh.fromSaved = false;
                solver::start(fresh);
            }
        }
        ImGui::EndDisabled();
    }

    void drawSearch() {
        auto progress = solver::progress();
        gd_style::progress(progress.best / 100.f, fmt::format("Лучший результат: {}%", progress.best).c_str());
        int seconds = static_cast<int>(progress.seconds);
        ImGui::Text("Время: %d:%02d", seconds / 60, seconds % 60);
        ImGui::SameLine(160);
        ImGui::Text("Попыток: %d", progress.attempts);
        if (progress.requiredCoins > 0) {
            ImGui::SameLine(340);
            ImGui::Text("Монет: %d из %d", progress.coins, progress.requiredCoins);
        }
        if (progress.requiredItems > 0) {
            ImGui::Text("Предметов для монет: %d из %d", progress.items, progress.requiredItems);
        }
    }
}

void bot_tab::draw() {
    auto* level = PlayLayer::get();
    if (level) {
        ImGui::Text("Уровень: %s", std::string(level->m_level->m_levelName).c_str());
        ImGui::TextDisabled(macro::exists(level->m_level) ? "Макрос записан" : "Макроса пока нет");
    } else {
        ImGui::TextWrapped("Зайди в уровень, чтобы бот прошёл его сам или записал твой макрос.");
    }
    ImGui::Spacing();

    if (bot::mode() == bot::Mode::Idle && !solver::active()) {
        drawOptions();
        bool queued = level_queue::state().running();
        if (queued) {
            ImGui::TextWrapped("Идёт автопрохождение. Чтобы запустить бота здесь, останови его на соседней вкладке.");
        }
        drawStart(level && !queued);
    } else if (gd_style::button("Стоп", {160, gd_style::BIG_HEIGHT}, gd_style::Tint::Red)) {
        solver::stop();
        bot::stop();
    }
    if (solver::active()) {
        ImGui::Spacing();
        drawSearch();
    }

    if (!bot::status().empty()) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", bot::status().c_str());
    }
}
