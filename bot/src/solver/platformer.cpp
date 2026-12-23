#include "platformer.hpp"
#include "../core/platformer_search.hpp"
#include "goals.hpp"
#include "respawn.hpp"

using namespace geode::prelude;

namespace solver::detail {
    namespace {
        constexpr int END_TRIGGER_ID = 3600;
        constexpr int CHECKPOINT_ID = 2063;
        // An exploration that finds nothing new for this many decisions (3 s) is abandoned.
        constexpr size_t IDLE_LIMIT = 360;
        // A checkpoint takes up to half a megabyte.
        constexpr size_t MAX_CHECKPOINTS = 3000;
        // Now and then a run begins at the level start: every cell may be a dead end.
        constexpr double FROM_START = 0.02;
        constexpr std::array<double, 3> TURN_CHANCES{0.005, 0.02, 0.06};
        constexpr double REPORT_EVERY = 15;

        struct Search {
            platformer::Archive archive;
            std::vector<CCPoint> finish;
            std::vector<GameObject*> checkpoints;
            // Level checkpoints touched by the running exploration, and by the way to each cell.
            std::vector<GameObject*> touched;
            std::unordered_map<uint64_t, std::vector<GameObject*>> touchedBy;
            float startDistance = 0;
            CCPoint closestAt;
            float highest = 0;
            double turnChance = TURN_CHANCES[1];
            Clock::time_point reported = Clock::now();
            // Deaths since the last report, by object and place.
            std::map<std::string, int> deaths;
            int idled = 0;
            int shortened = 0;
            int mismatches = 0;
        };

        Search search;

        // The distance to the nearest end trigger. 0 if the level has none.
        float distanceToFinish(CCPoint position) {
            float best = 0;
            for (auto const& finish : search.finish) {
                float distance = ccpDistance(position, finish);
                best = best == 0 ? distance : std::min(best, distance);
            }
            return best;
        }

        platformer::Motion motionOf(PlayerObject* p) {
            int kind = 0;
            for (bool flag : {p->m_isShip, p->m_isBird, p->m_isBall, p->m_isDart, p->m_isRobot, p->m_isSpider,
                              p->m_isSwing, p->m_isUpsideDown, p->m_vehicleSize < 1, p->m_isSideways}) {
                kind = kind << 1 | flag;
            }
            return {p->m_position.x, p->m_position.y, p->m_platformerXVelocity, p->m_yVelocity, p->m_isOnGround, kind};
        }

        void addCell(PlayLayer* layer, uint64_t key, uint64_t sector, size_t k) {
            auto* checkpoint = layer->createCheckpoint();
            checkpoint->retain();
            s.nodes.push_back({s.parent, k, layer->m_gameState.m_currentProgress, key, std::move(s.inputs)});
            s.parent = static_cast<int>(s.nodes.size() - 1);
            s.base = k;
            s.inputs.clear();
            s.idle = 0;

            if (auto old = s.cells.find(key); old != s.cells.end()) {
                ++search.shortened;
                if (old->second.checkpoint) {
                    old->second.checkpoint->release();
                }
            }
            auto position = layer->m_player1->m_position;
            s.cells.insert_or_assign(key, Cell{
                .node = s.parent,
                .checkpoint = checkpoint,
                .rng = GameToolbox::getfast_srand(),
                .player1 = practice_fix::capture(layer->m_player1),
                .player2 = practice_fix::capture(layer->m_player2),
                .coins = s.pickedCoins,
                .held = s.held,
                .nextGate = 0,
                .position = position,
            });
            search.touchedBy[key] = search.touched;

            float distance = distanceToFinish(position);
            if (search.archive.size() == 0 || distance < search.archive.closest()) {
                search.closestAt = position;
            }
            search.highest = std::max(search.highest, position.y);
            search.archive.put(key, sector, k, distance, static_cast<int>(search.touched.size()));
            s.best = std::max(s.best, platformerPercent());
            for (auto forgotten : search.archive.evict(MAX_CHECKPOINTS)) {
                auto& cell = s.cells.at(forgotten);
                cell.checkpoint->release();
                cell.checkpoint = nullptr;
            }
        }

        void report() {
            if (secondsSince(search.reported) < REPORT_EVERY) {
                return;
            }
            search.reported = Clock::now();
            auto const& archive = search.archive;
            log::info("platformer: {:.0f}s, {} attempts ({} idled), {} cells ({} live, {} shortened), {} sectors",
                secondsSince(s.started), s.attempts, search.idled, archive.size(), archive.live(), search.shortened,
                archive.sectors());
            log::info("platformer:   best {}%, {:.0f} from the finish at {:.0f},{:.0f}, highest y {:.0f}, level checkpoints {}/{}, coins {}",
                s.best, archive.closest(), search.closestAt.x, search.closestAt.y, search.highest, archive.stage(),
                search.checkpoints.size(), collectedCoins());
            std::vector<std::pair<int, std::string>> top;
            for (auto const& [cause, count] : search.deaths) {
                top.emplace_back(count, cause);
            }
            std::ranges::sort(top, std::greater{});
            for (size_t i = 0; i < std::min<size_t>(top.size(), 5); ++i) {
                log::info("platformer:   died {} x {}", top[i].first, top[i].second);
            }
            search.deaths.clear();
        }
    }

    void startPlatformer(PlayLayer* layer) {
        search = {};
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            if (object->m_objectID == END_TRIGGER_ID) {
                search.finish.push_back(object->getPosition());
                log::info("platformer: end trigger at {:.0f},{:.0f}", object->getPositionX(), object->getPositionY());
            } else if (object->m_objectID == CHECKPOINT_ID) {
                search.checkpoints.push_back(object);
            }
        }
        auto start = layer->m_player1->m_position;
        search.startDistance = distanceToFinish(start);
        log::info("platformer: start at {:.0f},{:.0f}, {:.0f} from the finish, {} level checkpoints", start.x, start.y,
            search.startDistance, search.checkpoints.size());
    }

    bool platformerBoundary(PlayLayer* layer) {
        size_t k = decisionAt(layer);
        if (k == s.lastDecision) {
            return true;
        }
        s.lastDecision = k;
        if (k > s.base) {
            std::array players{motionOf(layer->m_player1), motionOf(layer->m_player2)};
            size_t count = layer->m_gameState.m_isDualMode ? 2 : 1;
            platformer::Progress progress{itemsHash(layer), s.coins ? collectedCoins() : 0,
                static_cast<int>(search.touched.size())};
            auto key = platformer::cellKey(std::span(players).first(count), s.held, progress);
            if (search.archive.wants(key, k)) {
                addCell(layer, key, platformer::sectorKey(players[0], progress), k);
            } else if (++s.idle > IDLE_LIMIT) {
                ++search.idled;
                platformerRestart(layer);
                return false;
            }
        }
        s.want = platformer::nextHeld(s.want, {s.pressChance, s.releaseChance, search.turnChance}, s.random);
        return true;
    }

    void platformerTouch(PlayLayer* layer) {
        auto touches = [&](GameObject* object) {
            auto rect = object->getObjectRect();
            return layer->m_player1->getObjectRect().intersectsRect(rect) ||
                (layer->m_gameState.m_isDualMode && layer->m_player2->getObjectRect().intersectsRect(rect));
        };
        auto collect = [&](std::vector<GameObject*> const& objects, std::vector<GameObject*>& got) {
            for (auto* object : objects) {
                if (std::ranges::find(got, object) == got.end() && !object->m_isGroupDisabled && touches(object)) {
                    got.push_back(object);
                    log::debug("platformer: touched object {} at {:.0f}", object->m_objectID, object->getPositionX());
                }
            }
        };
        collect(search.checkpoints, search.touched);
        if (s.coins) {
            collect(s.coinObjects, s.pickedCoins);
        }
    }

    void platformerRunEnded(PlayLayer* layer) {
        auto position = layer->m_player1->m_position;
        ++search.deaths[fmt::format("{} (player x ~{:.0f}, y ~{:.0f})", s.died ? s.cause : "finished without coins",
            std::round(position.x / 60) * 60, std::round(position.y / 60) * 60)];
    }

    void platformerRestart(PlayLayer* layer) {
        report();
        std::optional<uint64_t> key;
        if (!std::bernoulli_distribution(FROM_START)(s.random)) {
            key = search.archive.pick(s.random);
        }
        if (key) {
            returnTo(layer, s.cells.at(*key));
            search.touched = search.touchedBy.at(*key);
        } else {
            restartFromStart(layer);
            search.touched.clear();
        }
        std::uniform_int_distribution<size_t> turn(0, TURN_CHANCES.size() - 1);
        search.turnChance = TURN_CHANCES[turn(s.random)];
    }

    int platformerPercent() {
        if (search.startDistance <= 0 || search.archive.size() == 0) {
            return 0;
        }
        return std::clamp(static_cast<int>(100 * (1 - search.archive.closest() / search.startDistance)), 0, 99);
    }

    void returnTo(PlayLayer* layer, Cell const& cell) {
        respawnAt(layer, cell);
        if (!layer->m_isPlatformer) {
            return;
        }
        auto const& node = s.nodes[cell.node];
        if (layer->m_gameState.m_currentProgress != node.frame && search.mismatches++ < 5) {
            log::warn("platformer: respawned at progress {}, the cell was taken at {}", layer->m_gameState.m_currentProgress,
                node.frame);
        }
        // A button held through a respawn stops acting until it is pressed again.
        s.held = cell.held & ~(buttons::LEFT | buttons::RIGHT);
        setHeld(layer, cell.held);
    }
}
