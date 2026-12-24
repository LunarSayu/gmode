#include "platformer.hpp"
#include "../core/platformer_distance.hpp"
#include "../core/platformer_search.hpp"
#include "goals.hpp"
#include "respawn.hpp"

using namespace geode::prelude;

namespace solver::detail {
    namespace {
        constexpr int END_TRIGGER_ID = 3600;
        constexpr int CHECKPOINT_ID = 2063;
        constexpr int SPAWN_TRIGGER_ID = 1268;
        constexpr int TELEPORT_TRIGGER_ID = 3022;
        // An exploration that finds nothing new for this many decisions (1.5 s) is abandoned.
        constexpr size_t IDLE_LIMIT = 180;
        // Most runs are made of whole moves; the rest flip buttons independently, which suits ships and waves.
        constexpr double MOVE_RUNS = 0.75;
        // Decisions between the checkpoints of one run: making them is a large part of the cost. While runs keep
        // getting nearer to the finish the level is easy there, and fewer do.
        constexpr size_t CELL_GAP = 12;
        constexpr size_t EASY_GAP = 48;
        constexpr int EASY_ATTEMPTS = 30;
        // A run that has not got nearer to the finish for this many decisions (5 s) ends: new spots alone would
        // let it wander for minutes, and all of that would be in the found path.
        constexpr size_t RUN_PATIENCE = 600;
        // How often the grid of what is where is made anew: things move.
        constexpr size_t GRID_EVERY = 240;
        // Per decision, the chance to press on an orb, and how long the press lasts at most: a dash goes on
        // for as long as the button is held.
        constexpr double ORB_PRESS = 0.2;
        constexpr int ORB_HOLD = 600;
        // Of all the simulation, waiting runs get at most this share.
        constexpr double WAIT_SHARE = 0.2;
        // The middle of a player standing on the game's ground is no higher than this.
        constexpr float ON_GROUND = 120;
        // Levels open ways on timers: some runs stand still instead of exploring, far more often when stuck,
        // for as long as something is under way but no longer than 40 s of level time.
        constexpr double WAIT_CHANCE = 0.02;
        constexpr double STUCK_WAIT_CHANCE = 0.1;
        constexpr size_t WAIT_LIMIT = 4800;
        // A waiting run leaves a cell every 4 s, so another run can wait on from there.
        constexpr size_t WAIT_STEP = 480;
        constexpr int WAIT_STEPS = 20;
        // A checkpoint takes up to half a megabyte.
        constexpr size_t MAX_CHECKPOINTS = 3000;
        // Now and then a run begins at the level start: every cell may be a dead end.
        constexpr double FROM_START = 0.02;
        constexpr std::array<double, 3> TURN_CHANCES{0.005, 0.02, 0.06};
        constexpr double REPORT_EVERY = 15;
        // The run from the start may finish this much later than the search did (2 s).
        constexpr unsigned VERIFY_MARGIN = 960;

        struct Search {
            platformer::Archive archive;
            // Where the player finishes, and the way there from everywhere. Without a way from the start
            // the straight line stands in for it.
            std::vector<CCPoint> finish;
            platformer::DistanceField field;
            // Spots some run has been to.
            std::unordered_set<uint64_t> spots;
            // Touch triggers that do something to the level, and those set off by the running exploration and
            // by the way to each cell. Setting off a new one is progress even where the player has been.
            std::vector<GameObject*> switches;
            std::vector<size_t> operated;
            std::unordered_map<uint64_t, std::vector<size_t>> operatedBy;
            // Which of them a toggle has switched off at the start, to tell when one is switched on or off.
            std::vector<bool> offAtStart;
            // A switch set off for the first time may open something later: the run stands and waits there once.
            std::vector<bool> watched;
            std::optional<size_t> toWatch;
            size_t waitedDecisions = 0;
            bool useField = false;
            // Progress of the playback when the search reached the finish, and the attempt that last got nearer.
            unsigned finishFrame = 0;
            float nearest = platformer::DistanceField::UNREACHABLE;
            int advancedAt = 0;
            std::vector<GameObject*> checkpoints;
            // Grouped solids and hazards: what may open or close the way.
            std::vector<GameObject*> movables;
            std::vector<GameObject*> orbs;
            // The same by where they are.
            platformer::Grid movableGrid;
            platformer::Grid checkpointGrid;
            platformer::Grid switchGrid;
            platformer::Grid orbGrid;
            size_t gridAge = 0;
            // The nearest the running exploration has got to the finish, the decision it did, whether it leans
            // that way, and how many runs ended for not getting nearer.
            float runNearest = platformer::DistanceField::UNREACHABLE;
            size_t runNearedAt = 0;
            bool leans = false;
            int wandered = 0;
            // How far one of them was seen to move near the nearest point, to tell a door that never opens.
            float movedAtFront = 0;
            // The running wait: the decision it began at and the steps already waited before it.
            bool waiting = false;
            bool waitsForSign = false;
            size_t waitStart = 0;
            int waitedBefore = 0;
            int waits = 0;
            size_t longestWait = 0;
            // Level checkpoints touched by the running exploration, and by the way to each cell.
            std::vector<GameObject*> touched;
            std::unordered_map<uint64_t, std::vector<GameObject*>> touchedBy;
            float startDistance = 0;
            CCPoint closestAt;
            // The corners of where cells have been.
            CCPoint low{1e9f, 1e9f};
            CCPoint high;
            // What the player has managed: the height stood at last, the highest one, and the highest jump.
            float ground = 0;
            float highestGround = 0;
            float highestJump = 0;
            double turnChance = TURN_CHANCES[1];
            bool useMoves = true;
            platformer::Moves moves;
            // The ground stood on at the last decision and where it was, to tell when it moves.
            GameObject* under = nullptr;
            CCPoint underAt;
            platformer::Ride ride;
            Clock::time_point reported = Clock::now();
            // Deaths since the last report, by object and place.
            std::map<std::string, int> deaths;
            int idled = 0;
            int shortened = 0;
            int mismatches = 0;
            // The run from the start has already been reported to differ.
            bool strayed = false;
        };

        Search search;

        // The distance to the nearest finish. 0 if the level has none.
        float distanceToFinish(CCPoint position) {
            float straight = 0;
            for (auto const& finish : search.finish) {
                float distance = ccpDistance(position, finish);
                straight = straight == 0 ? distance : std::min(straight, distance);
            }
            if (!search.useField) {
                return straight;
            }
            float way = search.field.at(position.x, position.y);
            // Off every known way: worse than the start.
            return way != platformer::DistanceField::UNREACHABLE ? way : search.startDistance + straight;
        }

        platformer::Rect rectOf(GameObject* object) {
            auto rect = object->getObjectRect();
            return {rect.getMinX(), rect.getMinY(), rect.getMaxX(), rect.getMaxY()};
        }

        bool inGroup(GameObject* object, int group) {
            for (int i = 0; object->m_groups && i < object->m_groupCount; ++i) {
                if ((*object->m_groups)[i] == group) {
                    return true;
                }
            }
            return false;
        }

        // Triggers are often fired by others: what the player has to reach is the touch trigger at the start of
        // that chain, which may lie far from the trigger itself.
        void addSources(std::vector<EffectGameObject*> const& spawners, EffectGameObject* trigger,
            std::vector<EffectGameObject*>& sources, int depth = 0) {
            if (trigger->m_isTouchTriggered) {
                sources.push_back(trigger);
                return;
            }
            if (!trigger->m_isSpawnTriggered || depth > 4) {
                return;
            }
            for (auto* spawner : spawners) {
                if (inGroup(trigger, spawner->m_targetGroupID)) {
                    addSources(spawners, spawner, sources, depth + 1);
                }
            }
        }

        // Triggers that change what the level is like, as opposed to what it looks and sounds like.
        bool operates(int id) {
            switch (id) {
                case 901: case 1049: case 1268: case 1346: case 1347: case 1585: case 1595: case 1611:
                case 1616: case 1811: case 1815: case 1817: case 3016: case 3022: case 3033: case 3640:
                    return true;
                default:
                    return false;
            }
        }

        // Triggers that move, turn or switch off what is in their target group.
        bool movesObjects(int id) {
            switch (id) {
                case 901: case 1049: case 1346: case 1347: case 1595: case 1611: case 1811: case 1812: case 1814:
                case 1815: case 2067: case 3006: case 3007: case 3008: case 3016: case 3033:
                    return true;
                default:
                    return false;
            }
        }

        std::unordered_set<int> movedGroups(PlayLayer* layer) {
            std::unordered_set<int> groups;
            for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
                if (movesObjects(object->m_objectID)) {
                    groups.insert(static_cast<EffectGameObject*>(object)->m_targetGroupID);
                }
            }
            return groups;
        }

        bool inAnyGroup(GameObject* object, std::unordered_set<int> const& groups) {
            for (int i = 0; object->m_groups && i < object->m_groupCount; ++i) {
                if (groups.contains((*object->m_groups)[i])) {
                    return true;
                }
            }
            return false;
        }

        // Walls and spikes in none of the `moved` groups stay where they are; the others may move or vanish,
        // and passable blocks let a jump through from below.
        void buildField(PlayLayer* layer, std::vector<EffectGameObject*> const& spawners,
            std::vector<platformer::Rect> const& finishes, std::unordered_set<int> const& moved) {
            float width = 0;
            float height = 0;
            for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
                width = std::max(width, object->getPositionX());
                height = std::max(height, object->getPositionY());
            }
            search.field = {width + 300, height + 300};
            for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
                auto type = object->getType();
                if ((type == GameObjectType::Solid || type == GameObjectType::Hazard) && !object->m_isNoTouch &&
                    !object->m_isPassable && !inAnyGroup(object, moved)) {
                    search.field.block(rectOf(object));
                } else if (object->m_objectID == TELEPORT_TRIGGER_ID) {
                    auto* teleport = static_cast<EffectGameObject*>(object);
                    std::vector<EffectGameObject*> sources;
                    addSources(spawners, teleport, sources);
                    for (auto* target : CCArrayExt<GameObject*>(layer->m_objects)) {
                        if (!inGroup(target, teleport->m_targetGroupID)) {
                            continue;
                        }
                        for (auto* source : sources) {
                            search.field.link(source->getPositionX(), source->getPositionY(), target->getPositionX(),
                                target->getPositionY());
                            log::info("platformer: teleport from {:.0f},{:.0f} to {:.0f},{:.0f}", source->getPositionX(),
                                source->getPositionY(), target->getPositionX(), target->getPositionY());
                        }
                        break;
                    }
                }
            }
            // A start on the game's ground means the level is played on it.
            if (layer->m_player1->m_position.y > ON_GROUND) {
                search.field.sealBelowFloors();
            }
            search.field.solve(finishes);
        }

        platformer::Motion motionOf(PlayerObject* p) {
            int kind = 0;
            for (bool flag : {p->m_isShip, p->m_isBird, p->m_isBall, p->m_isDart, p->m_isRobot, p->m_isSpider,
                              p->m_isSwing, p->m_isUpsideDown, p->m_vehicleSize < 1, p->m_isSideways}) {
                kind = kind << 1 | flag;
            }
            kind = kind << 1 | p->m_isDashing;
            return {p->m_position.x, p->m_position.y, p->m_platformerXVelocity, p->m_yVelocity, kind};
        }

        bool isOrb(GameObjectType type) {
            switch (type) {
                case GameObjectType::YellowJumpRing:
                case GameObjectType::PinkJumpRing:
                case GameObjectType::GravityRing:
                case GameObjectType::GreenRing:
                case GameObjectType::DropRing:
                case GameObjectType::RedJumpRing:
                case GameObjectType::CustomRing:
                case GameObjectType::DashRing:
                case GameObjectType::GravityDashRing:
                case GameObjectType::SpiderOrb:
                case GameObjectType::TeleportOrb:
                    return true;
                default:
                    return false;
            }
        }

        void buildGrids() {
            auto build = [](platformer::Grid& grid, std::vector<GameObject*> const& objects) {
                grid.clear();
                for (size_t i = 0; i < objects.size(); ++i) {
                    auto position = objects[i]->getRealPosition();
                    grid.add(static_cast<uint32_t>(i), position.x, position.y);
                }
            };
            build(search.movableGrid, search.movables);
            build(search.checkpointGrid, search.checkpoints);
            build(search.switchGrid, search.switches);
            build(search.orbGrid, search.orbs);
            search.gridAge = 0;
        }

        // The walk key toward the finish, 0 if neither side is nearer.
        bool touches(PlayLayer* layer, GameObject* object) {
            auto rect = object->getObjectRect();
            return layer->m_player1->getObjectRect().intersectsRect(rect) ||
                (layer->m_gameState.m_isDualMode && layer->m_player2->getObjectRect().intersectsRect(rect));
        }

        bool touchesOrb(PlayLayer* layer) {
            auto position = layer->m_player1->m_position;
            bool touching = false;
            search.orbGrid.around(position.x, position.y, 60, 60, [&](uint32_t i) {
                auto* orb = search.orbs[i];
                touching = touching || (!orb->m_isGroupDisabled && touches(layer, orb));
            });
            return touching;
        }

        // The walk key toward the finish, 0 if neither side is nearer.
        buttons::Mask towardFinish(CCPoint position) {
            float left = distanceToFinish({position.x - 60, position.y});
            float right = distanceToFinish({position.x + 60, position.y});
            return left < right ? buttons::LEFT : right < left ? buttons::RIGHT : 0;
        }

        // What the solids around the player look like now, and how far the furthest moved of them is.
        std::pair<uint64_t, float> levelState(platformer::Motion const& player) {
            uint64_t state = 0;
            float moved = 0;
            // Some slack: things have moved since the grid was made.
            search.movableGrid.around(player.x, player.y, platformer::NEAR_X + 100, platformer::NEAR_Y + 100, [&](uint32_t i) {
                auto* object = search.movables[i];
                auto now = object->getRealPosition();
                auto start = object->m_startPosition;
                platformer::Movable movable{now.x, now.y, static_cast<float>(start.x), static_cast<float>(start.y),
                    object->m_isGroupDisabled};
                uint64_t before = state;
                platformer::addState(state, i, movable, player);
                if (state != before) {
                    moved = std::max(moved, ccpDistance(now, start));
                }
            });
            return {state, moved};
        }

        // Ordered and delayed spawns not yet fired and moves still running: what waiting can be for.
        std::pair<int, int> underWay(PlayLayer* layer) {
            auto running = [](auto const& actions) {
                return static_cast<int>(std::ranges::count_if(actions,
                    [](auto const& action) { return !action.m_finished && !action.m_disabled; }));
            };
            auto* effects = layer->m_effectManager;
            return {running(effects->m_spawnTriggerActions), running(effects->m_unkVector560)};
        }

        bool pending(PlayLayer* layer) {
            auto [spawns, moves] = underWay(layer);
            return spawns > 0 || moves > 0;
        }

        bool mayWait() {
            return search.waitedDecisions * (DECISION / 2) <= s.ticks * WAIT_SHARE;
        }

        // Whether the player stands on something that has moved since the last decision.
        bool carried(PlayerObject* player) {
            auto* ground = player->m_isOnGround ? player->m_lastGroundObject : nullptr;
            CCPoint at = ground ? ground->getRealPosition() : CCPoint{};
            bool moved = ground && ground == search.under && ccpDistance(at, search.underAt) > 0.01f;
            search.under = ground;
            search.underAt = at;
            return moved;
        }

        void startWaiting(PlayLayer* layer, size_t k, int waitedBefore) {
            ++search.waits;
            search.waiting = true;
            search.waitStart = k;
            search.waitedBefore = waitedBefore;
            search.waitsForSign = pending(layer);
        }

        uint64_t collectedItems(PlayLayer* layer) {
            uint64_t sum = 0;
            for (auto [id, value] : layer->m_effectManager->m_itemCountMap) {
                sum += std::max(value, 0);
            }
            return sum;
        }

        void addCell(PlayLayer* layer, uint64_t key, uint64_t place, uint64_t sector, size_t k, int waited) {
            auto* checkpoint = layer->createCheckpoint();
            checkpoint->retain();
            s.nodes.push_back({s.parent, k, layer->m_gameState.m_currentProgress, key, std::move(s.inputs)});
            s.parent = static_cast<int>(s.nodes.size() - 1);
            s.base = k;
            s.inputs.clear();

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
                .items = itemScore(layer),
                .heading = heading(layer->m_player1),
            });
            search.touchedBy[key] = search.touched;
            search.operatedBy[key] = search.operated;

            float distance = distanceToFinish(position);
            if (search.archive.size() == 0 || distance < search.archive.closest()) {
                search.closestAt = position;
            }
            search.low = ccp(std::min(search.low.x, position.x), std::min(search.low.y, position.y));
            search.high = ccp(std::max(search.high.x, position.x), std::max(search.high.y, position.y));
            if (distance + platformer::DistanceField::TILE < search.nearest) {
                search.nearest = distance;
                search.advancedAt = s.attempts;
                search.movedAtFront = 0;
            }
            search.archive.put(key, place, sector, k, distance, static_cast<int>(search.touched.size()),
                {layer->m_player1->m_isOnGround, pending(layer), waited}, static_cast<int>(search.operated.size()),
                {static_cast<int>(position.x / platformer::SECTOR), static_cast<int>(position.y / platformer::SECTOR)});
            s.best = std::max(s.best, platformerPercent());
            for (auto forgotten : search.archive.evict(MAX_CHECKPOINTS)) {
                auto& cell = s.cells.at(forgotten);
                cell.checkpoint->release();
                cell.checkpoint = nullptr;
            }
        }

        // The way the field leads from the start, a point every 300 units and at each teleport.
        void logWay(CCPoint start) {
            auto way = search.field.way(start.x, start.y);
            std::string line;
            int air = 0;
            for (size_t i = 0; i < way.size(); ++i) {
                air += way[i].air;
                bool jumps = i + 1 < way.size() &&
                    std::abs(way[i + 1].x - way[i].x) + std::abs(way[i + 1].y - way[i].y) > platformer::DistanceField::TILE * 1.5f;
                if (i % 10 == 0 || jumps || i + 1 == way.size()) {
                    line += fmt::format(" {:.0f},{:.0f}{}{}", way[i].x, way[i].y, way[i].air ? "a" : "", jumps ? " =>" : "");
                }
            }
            log::info("platformer: the way from the start, {} tiles, {} through the air:{}", way.size(), air, line);
        }

        void report(PlayLayer* layer) {
            if (secondsSince(search.reported) < REPORT_EVERY) {
                return;
            }
            search.reported = Clock::now();
            auto const& archive = search.archive;
            log::info("platformer: {:.0f}s, {} attempts ({} idled), {} cells ({} live, {} shortened) at {} spots, {} sectors",
                secondsSince(s.started), s.attempts, search.idled, archive.size(), archive.live(), search.shortened,
                search.spots.size(), archive.sectors());
            log::info("platformer:   {} attempts since getting nearer; near that point solids have moved up to {:.0f}",
                s.attempts - search.advancedAt, search.movedAtFront);
            log::info("platformer:   best {}%, {:.0f} from the finish at {:.0f},{:.0f}, level checkpoints {}/{}, coins {}",
                s.best, archive.closest(), search.closestAt.x, search.closestAt.y, archive.stage(),
                search.checkpoints.size(), collectedCoins());
            log::info("platformer:   cells from x {:.0f} to {:.0f}, y {:.0f} to {:.0f}", search.low.x, search.high.x,
                search.low.y, search.high.y);
            auto [spawns, moves] = underWay(layer);
            log::info("platformer:   highest jump {:.0f} from the ground under it, highest ground stood on y {:.0f}",
                search.highestJump, search.highestGround);
            log::info("platformer:   {} of {} switches set off by the running attempt", search.operated.size(),
                search.switches.size());
            log::info("platformer:   {} runs ended for wandering", search.wandered);
            log::info("platformer:   {} waiting runs, the longest {:.0f}s; now under way: {} spawns, {} moves", search.waits,
                search.longestWait / 120.0, spawns, moves);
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
        std::vector<platformer::Rect> finishes;
        std::vector<EffectGameObject*> spawners;
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            auto type = object->getType();
            if ((type == GameObjectType::Solid || type == GameObjectType::Hazard) && object->m_groupCount > 0) {
                search.movables.push_back(object);
            } else if (isOrb(type)) {
                search.orbs.push_back(object);
            } else if (object->m_objectID == SPAWN_TRIGGER_ID) {
                spawners.push_back(static_cast<EffectGameObject*>(object));
            }
        }
        std::set<std::pair<int, int>> places;
        for (auto* object : CCArrayExt<GameObject*>(layer->m_objects)) {
            // Triggers stacked in one place are set off together: one thing.
            if (auto* trigger = typeinfo_cast<EffectGameObject*>(object);
                trigger && trigger->m_isTouchTriggered && operates(object->m_objectID) &&
                places.emplace(static_cast<int>(object->getPositionX()), static_cast<int>(object->getPositionY())).second) {
                search.switches.push_back(object);
            }
            if (object->m_objectID == END_TRIGGER_ID) {
                log::info("platformer: end trigger at {:.0f},{:.0f}", object->getPositionX(), object->getPositionY());
                std::vector<EffectGameObject*> sources;
                addSources(spawners, static_cast<EffectGameObject*>(object), sources);
                if (sources.empty()) {
                    sources.push_back(static_cast<EffectGameObject*>(object));
                }
                for (auto* source : sources) {
                    search.finish.push_back(source->getPosition());
                    finishes.push_back(rectOf(source));
                    log::info("platformer: finish at {:.0f},{:.0f}, object {}", source->getPositionX(),
                        source->getPositionY(), source->m_objectID);
                }
            } else if (object->m_objectID == CHECKPOINT_ID) {
                search.checkpoints.push_back(object);
            }
        }
        for (auto* object : search.switches) {
            search.offAtStart.push_back(object->m_isGroupDisabled);
        }
        search.watched.resize(search.switches.size());
        buildGrids();
        auto start = layer->m_player1->m_position;
        search.startDistance = distanceToFinish(start);
        if (!finishes.empty()) {
            auto moved = movedGroups(layer);
            buildField(layer, spawners, finishes, moved);
            float way = search.field.at(start.x, start.y);
            // Something opens a way by means not known here: then every grouped wall counts as open.
            if (way == platformer::DistanceField::UNREACHABLE) {
                for (auto* object : search.movables) {
                    for (int i = 0; object->m_groups && i < object->m_groupCount; ++i) {
                        moved.insert((*object->m_groups)[i]);
                    }
                }
                buildField(layer, spawners, finishes, moved);
                way = search.field.at(start.x, start.y);
            }
            search.useField = way != platformer::DistanceField::UNREACHABLE;
            if (search.useField) {
                search.startDistance = way;
                logWay(start);
            }
        }
        log::info("platformer: start at {:.0f},{:.0f}, {:.0f} from the finish {}, {} level checkpoints, {} movable solids, {} switches",
            start.x, start.y,
            search.startDistance, search.useField ? "around the walls" : "in a straight line", search.checkpoints.size(),
            search.movables.size(), search.switches.size());
    }

    bool platformerBoundary(PlayLayer* layer) {
        size_t k = decisionAt(layer);
        if (k == s.lastDecision) {
            return true;
        }
        s.lastDecision = k;
        auto* player = layer->m_player1;
        std::optional<buttons::Mask> riding;
        if (!search.waiting) {
            riding = search.ride.next(carried(player), s.random);
        }
        // Riding is neither wandering nor standing idle.
        if (riding) {
            search.runNearedAt = k;
            s.idle = 0;
        }
        if (player->m_isOnGround) {
            search.ground = player->m_position.y;
            search.highestGround = std::max(search.highestGround, search.ground);
        } else if (search.ground > 0) {
            search.highestJump = std::max(search.highestJump, player->m_position.y - search.ground);
        }
        if (++search.gridAge >= GRID_EVERY) {
            buildGrids();
        }
        if (k > s.base) {
            float distance = distanceToFinish(player->m_position);
            if (distance + platformer::DistanceField::TILE < search.runNearest) {
                search.runNearest = distance;
                search.runNearedAt = k;
            }
            std::array players{motionOf(layer->m_player1), motionOf(layer->m_player2)};
            size_t count = layer->m_gameState.m_isDualMode ? 2 : 1;
            auto items = itemsHash(layer);
            if (s.coins) {
                mixGoals(items, layer);
            }
            if (search.toWatch && !search.waiting && player->m_isOnGround && pending(layer) && mayWait()) {
                search.watched[*search.toWatch] = true;
                search.toWatch.reset();
                startWaiting(layer, k, 0);
            }
            int waited = 0;
            if (search.waiting) {
                ++search.waitedDecisions;
                // Standing is not wandering.
                search.runNearedAt = k;
                size_t standing = k - search.waitStart;
                search.longestWait = std::max(search.longestWait, standing);
                waited = std::min(search.waitedBefore + static_cast<int>(standing / WAIT_STEP), WAIT_STEPS);
                // Once nothing is under way the run explores on from where it stands.
                if (standing >= WAIT_LIMIT || (search.waitsForSign && !pending(layer))) {
                    search.waiting = false;
                }
            }
            platformer::Progress progress{items, s.coins ? collectedCoins() : 0, static_cast<int>(search.touched.size()),
                waited};
            for (size_t index : search.operated) {
                platformer::addOperated(progress.operated, index);
            }
            progress.switched = static_cast<int>(search.operated.size());
            for (size_t i = 0; i < search.switches.size(); ++i) {
                if (search.switches[i]->m_isGroupDisabled != search.offAtStart[i]) {
                    platformer::addOperated(progress.operated, search.switches.size() + i);
                    ++progress.switched;
                }
            }
            progress.collected = collectedItems(layer);
            auto [level, moved] = levelState(players[0]);
            if (ccpDistance(layer->m_player1->m_position, search.closestAt) < platformer::NEAR_X) {
                search.movedAtFront = std::max(search.movedAtFront, moved);
            }
            auto key = platformer::cellKey(std::span(players).first(count), s.held, progress, level);
            auto place = platformer::cellKey(std::span(players).first(count), s.held, progress);
            bool wanted = search.archive.wants(key, place, k);
            size_t gap = s.attempts - search.advancedAt < EASY_ATTEMPTS ? EASY_GAP : CELL_GAP;
            if (wanted && k >= s.base + gap) {
                addCell(layer, key, place, platformer::sectorKey(players[0], progress), k, waited);
            }
            // Only new spots keep a run going: speeds, buttons and things that move for ever give old spots new
            // cells without end.
            if (search.spots.insert(platformer::spotKey(players[0], progress)).second) {
                s.idle = 0;
            } else if (!search.waiting && ++s.idle > IDLE_LIMIT) {
                ++search.idled;
                platformerRestart(layer);
                return false;
            }
            if (!search.waiting && k > search.runNearedAt + RUN_PATIENCE) {
                ++search.wandered;
                platformerRestart(layer);
                return false;
            }
        }
        s.want = search.waiting ? 0
            : riding ? *riding
            : search.useMoves ? search.moves.next(s.want, s.random, search.leans ? towardFinish(player->m_position) : 0)
            : platformer::nextHeld(s.want, {s.pressChance, s.releaseChance, search.turnChance}, s.random);
        if (!search.waiting && touchesOrb(layer) && std::bernoulli_distribution(ORB_PRESS)(s.random)) {
            if (!(s.want & buttons::JUMP)) {
                s.want |= buttons::JUMP;
                search.moves.hold = platformer::Moves::span(1, ORB_HOLD, s.random);
            } else if (!player->m_isDashing) {
                // A button held since before the orb does not use it: let go, to press again.
                s.want &= ~buttons::JUMP;
                search.moves.wait = 1;
            }
        }
        return true;
    }

    void platformerTouch(PlayLayer* layer) {
        auto position = layer->m_player1->m_position;
        // Only what is near: levels have thousands of checkpoints, and their rects are not worth asking for.
        search.checkpointGrid.around(position.x, position.y, 100, 100, [&](uint32_t i) {
            auto* object = search.checkpoints[i];
            if (std::abs(object->getPositionX() - position.x) < platformer::SECTOR &&
                std::ranges::find(search.touched, object) == search.touched.end() && !object->m_isGroupDisabled &&
                touches(layer, object)) {
                search.touched.push_back(object);
                log::debug("platformer: touched level checkpoint at {:.0f}", object->getPositionX());
            }
        });
        search.switchGrid.around(position.x, position.y, 100, 100, [&](uint32_t i) {
            auto* object = search.switches[i];
            if (std::abs(object->getPositionX() - position.x) < platformer::SECTOR &&
                std::ranges::find(search.operated, i) == search.operated.end() && !object->m_isGroupDisabled &&
                touches(layer, object)) {
                search.operated.push_back(i);
                if (!search.watched[i]) {
                    search.toWatch = i;
                    log::debug("platformer: set off the switch at {:.0f},{:.0f}", object->getPositionX(),
                        object->getPositionY());
                }
            }
        });
        if (s.coins) {
            for (auto* coin : s.coinObjects) {
                if (std::ranges::find(s.pickedCoins, coin) == s.pickedCoins.end() && !coin->m_isGroupDisabled &&
                    touches(layer, coin)) {
                    s.pickedCoins.push_back(coin);
                }
            }
        }
    }

    void platformerRunEnded(PlayLayer* layer) {
        auto position = layer->m_player1->m_position;
        ++search.deaths[fmt::format("{} (player x ~{:.0f}, y ~{:.0f})", s.died ? s.cause : "finished without coins",
            std::round(position.x / 60) * 60, std::round(position.y / 60) * 60)];
    }

    void platformerRestart(PlayLayer* layer) {
        report(layer);
        int stale = s.attempts - search.advancedAt;
        // Waits are long: without a limit they would eat half of the search.
        bool wait = std::bernoulli_distribution(stale > platformer::STUCK_PATIENCE ? STUCK_WAIT_CHANCE : WAIT_CHANCE)(s.random) &&
            mayWait();
        search.waiting = false;
        search.toWatch.reset();
        std::optional<uint64_t> key;
        if (!std::bernoulli_distribution(FROM_START)(s.random)) {
            key = search.archive.pick(s.random, stale, wait);
            // No cell to wait in.
            if (!key && wait) {
                wait = false;
                key = search.archive.pick(s.random, stale);
            }
        }
        if (key) {
            returnTo(layer, s.cells.at(*key));
            search.touched = search.touchedBy.at(*key);
            search.operated = search.operatedBy.at(*key);
            if (wait) {
                startWaiting(layer, s.base, search.archive.waited(*key));
            }
        } else {
            restartFromStart(layer);
            search.touched.clear();
            search.operated.clear();
        }
        std::uniform_int_distribution<size_t> turn(0, TURN_CHANCES.size() - 1);
        search.turnChance = TURN_CHANCES[turn(s.random)];
        search.useMoves = std::bernoulli_distribution(MOVE_RUNS)(s.random);
        search.moves = {};
        search.under = nullptr;
        search.ride = {};
        // Where the run stands now is not where the last one stood.
        search.ground = 0;
        // Things are back where they were when the cell was taken.
        buildGrids();
        search.runNearest = key ? distanceToFinish(s.cells.at(*key).position) : search.startDistance;
        search.runNearedAt = s.base;
        // Half of the runs lean toward the finish, unless that has stopped helping.
        search.leans = std::bernoulli_distribution(stale > platformer::STUCK_PATIENCE ? 0.1 : 0.5)(s.random);
        // A cell taken in the middle of a jump holds on for a while.
        if (s.want & buttons::JUMP) {
            search.moves.hold = std::uniform_int_distribution<int>(1, 40)(s.random);
        }
    }

    void platformerFinished(PlayLayer* layer) {
        search.finishFrame = layer->m_gameState.m_currentProgress;
        log::info("platformer: reached the finish after {:.0f}s, {} attempts, {} cells; the path is {:.1f}s of play",
            secondsSince(s.started), s.attempts, s.cells.size(), search.finishFrame / 480.0);
    }

    void platformerVerifyBoundary(PlayLayer* layer) {
        unsigned frame = layer->m_gameState.m_currentProgress;
        auto position = layer->m_player1->m_position;
        while (s.nextAnchor < s.anchors.size() && s.anchors[s.nextAnchor].frame <= frame) {
            auto const& anchor = s.anchors[s.nextAnchor++];
            auto const& expected = anchor.cell->player1.m_position;
            if (anchor.frame == frame && !search.strayed && ccpDistance(position, expected) > 1) {
                search.strayed = true;
                log::info("platformer: the run from the start left the found path at progress {}: {:.1f},{:.1f} instead of {:.1f},{:.1f}",
                    frame, position.x, position.y, expected.x, expected.y);
            }
        }
        // A run that went astray may never die.
        if (frame > search.finishFrame + VERIFY_MARGIN) {
            s.died = true;
            s.cause = "did not reach the finish";
            log::info("platformer: the run from the start did not reach the finish, it stopped at {:.0f},{:.0f}", position.x,
                position.y);
        }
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
