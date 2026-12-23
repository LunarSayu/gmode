#pragma once

#include "buttons.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <span>
#include <unordered_map>
#include <vector>

// The game-free part of the platformer search: what counts as a new state, which one to explore
// next, which to forget, and how the random buttons change.
namespace platformer {
    // States closer than this are the same cell; cells are picked by sector first, so that every
    // part of the level gets explored however many cells it holds.
    inline constexpr float CELL = 20;
    inline constexpr float SECTOR = 160;
    // Slower than this counts as standing still.
    inline constexpr double MOVING = 0.5;
    // Half of the picks favor sectors near the finish and past more level checkpoints.
    inline constexpr double GOAL_PULL = 3;
    inline constexpr double GOAL_SCALE = 450;
    inline constexpr double STAGE_FALLOFF = 3;

    struct Motion {
        float x = 0;
        float y = 0;
        double xVelocity = 0;
        double yVelocity = 0;
        bool onGround = false;
        int kind = 0;  // game mode, size and gravity
    };

    // What separates states besides where the players are.
    struct Progress {
        uint64_t items = 0;
        int coins = 0;
        int stage = 0;  // level checkpoints touched
    };

    inline void mix(uint64_t& hash, int64_t value) {
        hash = (hash ^ static_cast<uint64_t>(value)) * 0x9e3779b97f4a7c15;
        hash ^= hash >> 29;
    }

    inline int direction(double velocity) {
        return (velocity > MOVING) - (velocity < -MOVING);
    }

    inline int64_t step(float position, float size) {
        return static_cast<int64_t>(std::floor(position / size));
    }

    inline void mixProgress(uint64_t& hash, Progress const& progress) {
        mix(hash, static_cast<int64_t>(progress.items));
        mix(hash, progress.coins);
        mix(hash, progress.stage);
    }

    inline uint64_t cellKey(std::span<Motion const> players, buttons::Mask held, Progress const& progress) {
        uint64_t key = 0;
        for (auto const& p : players) {
            mix(key, step(p.x, CELL));
            mix(key, step(p.y, CELL));
            mix(key, direction(p.xVelocity));
            mix(key, direction(p.yVelocity));
            mix(key, p.onGround);
            mix(key, p.kind);
        }
        mix(key, held);
        mixProgress(key, progress);
        return key;
    }

    inline uint64_t sectorKey(Motion const& p, Progress const& progress) {
        uint64_t key = 0;
        mix(key, step(p.x, SECTOR));
        mix(key, step(p.y, SECTOR));
        mixProgress(key, progress);
        return key;
    }

    struct Chances {
        double press = 0;    // jump, per decision
        double release = 0;
        double turn = 0;     // changing between left, right and standing
    };

    // Never holds left and right at once.
    inline buttons::Mask nextHeld(buttons::Mask held, Chances const& chances, std::mt19937_64& random) {
        if (std::bernoulli_distribution(held & buttons::JUMP ? chances.release : chances.press)(random)) {
            held ^= buttons::JUMP;
        }
        if (std::bernoulli_distribution(chances.turn)(random)) {
            constexpr buttons::Mask DIRECTIONS[]{0, buttons::LEFT, buttons::RIGHT};
            double weights[3];
            for (int i = 0; i < 3; ++i) {
                bool current = (held & (buttons::LEFT | buttons::RIGHT)) == DIRECTIONS[i];
                // Standing still explores little: it is picked a quarter as often as walking.
                weights[i] = current ? 0 : DIRECTIONS[i] ? 4 : 1;
            }
            std::discrete_distribution<int> distribution(std::begin(weights), std::end(weights));
            held = static_cast<buttons::Mask>((held & ~(buttons::LEFT | buttons::RIGHT)) | DIRECTIONS[distribution(random)]);
        }
        return held;
    }

    // Bookkeeping of the reached cells. The caller keeps what is needed to return to them.
    class Archive {
    public:
        // A cell worth storing: not seen yet, or reached in clearly fewer decisions than before.
        bool wants(uint64_t key, size_t cost) const {
            auto it = m_cells.find(key);
            return it == m_cells.end() || cost + std::max<size_t>(60, it->second.cost / 10) < it->second.cost;
        }

        // `distance` is to the finish. Replacing a cell keeps its place and its visits.
        void put(uint64_t key, uint64_t sector, size_t cost, float distance, int stage) {
            auto [cell, added] = m_cells.try_emplace(key, Cell{sector, cost});
            cell->second.cost = cost;
            auto [it, newSector] = m_sectors.try_emplace(cell->second.sector, Sector{.distance = distance, .stage = stage});
            auto& home = it->second;
            if (newSector) {
                m_order.push_back(cell->second.sector);
            }
            if (added) {
                home.cells.push_back(key);
            }
            if (added || !cell->second.live) {
                cell->second.live = true;
                ++home.live;
                ++m_live;
            }
            home.distance = std::min(home.distance, distance);
            m_closest = std::min(m_closest, distance);
            m_stage = std::max(m_stage, stage);
        }

        // A live cell to explore from, counted as visited. Empty if there is none.
        std::optional<uint64_t> pick(std::mt19937_64& random) {
            if (m_live == 0) {
                return std::nullopt;
            }
            bool greedy = std::bernoulli_distribution(0.5)(random);
            std::vector<double> weights;
            weights.reserve(m_order.size());
            for (auto key : m_order) {
                weights.push_back(weight(m_sectors.at(key), greedy));
            }
            auto& sector = m_sectors.at(m_order[std::discrete_distribution<size_t>(weights.begin(), weights.end())(random)]);
            weights.clear();
            for (auto key : sector.cells) {
                auto const& cell = m_cells.at(key);
                weights.push_back(cell.live ? 1.0 / (1 + cell.visits) : 0);
            }
            auto key = sector.cells[std::discrete_distribution<size_t>(weights.begin(), weights.end())(random)];
            ++sector.picks;
            ++m_cells.at(key).visits;
            return key;
        }

        // Over `limit` live cells, forgets the most visited down to 80% of it, sparing the last
        // one of each sector while it can. Returns the forgotten keys.
        std::vector<uint64_t> evict(size_t limit) {
            std::vector<uint64_t> forgotten;
            if (m_live <= limit) {
                return forgotten;
            }
            std::vector<std::pair<int, uint64_t>> candidates;
            for (auto const& [key, cell] : m_cells) {
                if (cell.live) {
                    candidates.emplace_back(cell.visits, key);
                }
            }
            std::ranges::sort(candidates, std::greater{});
            size_t target = limit - limit / 5;
            for (bool spare : {true, false}) {
                for (auto [visits, key] : candidates) {
                    if (m_live <= target) {
                        return forgotten;
                    }
                    auto& cell = m_cells.at(key);
                    auto& sector = m_sectors.at(cell.sector);
                    if (cell.live && !(spare && sector.live == 1)) {
                        cell.live = false;
                        --sector.live;
                        --m_live;
                        forgotten.push_back(key);
                    }
                }
            }
            return forgotten;
        }

        size_t size() const { return m_cells.size(); }
        size_t live() const { return m_live; }
        size_t sectors() const { return m_sectors.size(); }
        // The smallest distance to the finish and the most level checkpoints of any cell.
        float closest() const { return m_closest; }
        int stage() const { return m_stage; }

    private:
        struct Cell {
            uint64_t sector;
            size_t cost;
            int visits = 0;
            bool live = false;
        };

        struct Sector {
            std::vector<uint64_t> cells{};
            size_t live = 0;
            int picks = 0;
            float distance = 0;
            int stage = 0;
        };

        double weight(Sector const& sector, bool greedy) const {
            if (sector.live == 0) {
                return 0;
            }
            double weight = 1.0 / (1 + sector.picks);
            if (greedy) {
                weight *= 1 + GOAL_PULL * std::exp(-(sector.distance - m_closest) / GOAL_SCALE);
                weight /= std::pow(STAGE_FALLOFF, std::min(m_stage - sector.stage, 2));
            }
            return weight;
        }

        std::unordered_map<uint64_t, Cell> m_cells;
        std::unordered_map<uint64_t, Sector> m_sectors;
        // Sector keys in the order found, so a seeded search repeats.
        std::vector<uint64_t> m_order;
        size_t m_live = 0;
        float m_closest = 1e9f;
        int m_stage = 0;
    };
}
