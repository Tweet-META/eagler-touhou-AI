#pragma once

#include "Seat.hpp"
#include "../game/GameState.hpp"
#include "../game/LaserWorld.hpp"
#include "../game/PlayerSystem.hpp"
#include <limits>

namespace eagler::ai::online {

extern "C" EMSCRIPTEN_KEEPALIVE void eagler_ai_ufo_mode(int value) {
    value = std::clamp(value, 0, 1);
    if (aiSeat.ufoMode != value) aiSeat.reset();
    aiSeat.ufoMode = value;
}

inline CollectionTrack predictTh12Token(const th12::item_system::Entity& item, float rate, Vec2 halfSize, int horizon) {
    CollectionTrack track;
    track.halfSize = halfSize;
    track.positions[0] = {item.position.x, item.position.y};
    Vec2 velocity{item.velocity.x * rate, item.velocity.y * rate};
    for (int tick = 1; tick <= horizon; ++tick) {
        const auto last = track.positions[tick - 1];
        const Vec2 position{last.x + velocity.x, last.y + velocity.y};
        track.positions[tick] = position;
        if (item.elapsed + (tick - 1) * rate >= 1200) continue;
        if ((position.x <= -176 && velocity.x < 0) || (position.x >= 176 && velocity.x > 0)) velocity.x = -velocity.x;
        if ((position.y <= 160 && velocity.y < 0) || (position.y >= 370 && velocity.y > 0)) velocity.y = -velocity.y;
    }
    return track;
}

inline bool th12ShotRisksUfo(const th12::multiplayer::Pilot& pilot, const th12::Loadout& loadout,
                            const th12::Enemy& ufo) {
    const int level = std::clamp(pilot.resources.power / loadout.powerStep, 0, loadout.maxLevel);
    // Check either movement speed: focus can change on the same input as fire.
    for (const int group : {level, level + loadout.maxLevel + 1}) {
        if (group >= int(loadout.groups.size())) continue;
        for (const auto& shot : loadout.groups[group]) {
            // Homing and Sanae A's turning shots can hit outside the launch lane.
            if (shot.update == 1 || shot.update == 3) return true;
            const auto* option = shot.option && shot.option <= pilot.playerMotion.count
                ? &pilot.playerMotion.options[shot.option - 1] : nullptr;
            const float x = (option ? option->x : pilot.px) / 128.f + shot.x;
            const float y = (option ? option->y : pilot.py) / 128.f + shot.y;
            const float padding = shot.extraCallback == 1 ? 40.f : 16.f;
            const float halfWidth = (ufo.hitWidth + shot.w) * .5f + padding;
            const float halfHeight = (ufo.hitHeight + shot.h) * .5f + padding;
            const float dx = shot.type == 2 ? 0.f : std::cos(shot.angle);
            const float dy = shot.type == 2 ? -1.f : std::sin(shot.angle);
            float first = 0, last = 540;
            const auto crossesAxis = [&](float delta, float direction, float half) {
                if (std::abs(direction) < .0001f) return std::abs(delta) <= half;
                const float a = (delta - half) / direction, b = (delta + half) / direction;
                first = std::max(first, std::min(a, b));
                last = std::min(last, std::max(a, b));
                return first <= last;
            };
            if (crossesAxis(ufo.x - x, dx, halfWidth) && crossesAxis(ufo.y - y, dy, halfHeight)) return true;
        }
    }
    return false;
}

inline void captureTh12(Netplay::FrameInput& input, unsigned seat, unsigned captureFrame,
                        bool playing) {
    using namespace th12;
    using namespace th12::multiplayer;
    constexpr std::uint16_t focus = 8;
    aiSeat.capture(input, {16, 32, 64, 128, focus}, seat, captureFrame, unsigned(stageNumber), playing,
        [&](Snapshot& out) {
            if (seat >= options.count) return false;
            const auto& pilot = pilots[seat];
            if (pilot.ghost || pilot.playerState != 1) return false;
            const auto& shot = loadouts[pilot.character * 2 + pilot.shot];
            const float half = eb::playerHitboxes[pilot.character] * .5f;
            const float rate = gameSpeed;
            const auto movementSpeed = [&](float speed) {
                const int fixedSpeed = int(speed * pilot.playerBomb.speedMultiplier * 128);
                return int(float(double(fixedSpeed) * rate)) / 128.f;
            };
            const bool liveEnemies = std::any_of(enemies.begin(), enemies.end(), [](const auto& enemy) { return enemy->active; });
            const bool canFocus = movementFocus(focus, rate == 1 ? frame : int(pilot.playerTotalTime), liveEnemies);
            auto& world = out.world;
            world.bounds = {-184, 32, 184, 432};
            world.goal = {0, 368};
            world.player.position = {pilot.px / 128.f, pilot.py / 128.f};
            world.player.boxHalfSize = Vec2{half, half};
            world.player.orthogonalCircleRadius = eb::playerHitboxes[pilot.character];
            world.player.orthogonalBodyRadius = shot.hit;
            world.player.fastSpeed = movementSpeed(shot.speed);
            world.player.slowSpeed = movementSpeed(canFocus ? shot.focus : shot.speed);
            world.player.diagonalSpeeds = Vec2{movementSpeed(shot.diag), movementSpeed(canFocus ? shot.focusDiag : shot.diag)};
            world.player.invulnerableFrames = std::max(0, pilot.invuln - 1);
            out.canBomb = !options.challenge && pilot.resources.bombs > 0 &&
                          !pilot.playerBomb.active && !pilot.invuln && !(pilot.playerFlags & 2u);
            for (unsigned other = 0; other < options.count; ++other) {
                if (other == seat) continue;
                const auto& peer = pilots[other];
                const Vec2 position{peer.px / 128.f, peer.py / 128.f};
                if (peer.ghost) {
                    if (pilot.resources.lives > 0) out.rescue(position);
                } else if (!out.teammate && peer.playerState == 1) {
                    out.teammate = position;
                }
            }
            for (const auto& projectile : bullets) {
                if (!projectile.active || projectile.friendly) continue;
                const auto& bullet = projectile.enemy;
                if (bullet.phase != eb::Phase::Alive &&
                    !(bullet.phase == eb::Phase::Spawning && bullet.collisionAge >= 8)) continue;
                const auto& appearance = eb::appearances[bullet.type];
                const Vec2 center{bullet.x, bullet.y}, velocity{bullet.vx * rate, bullet.vy * rate};
                if (appearance.effect == 2) out.circle(center, appearance.hitbox, velocity);
                else out.box(center, {appearance.hitbox * .5f, appearance.hitbox * .5f}, velocity);
            }
            out.boss = primaryBoss() != nullptr;
            constexpr int fourSeconds = 4 * 60;
            const bool waitingForUfoFill = ufoManager.phase == ufo_system::Phase::Active &&
                ufoManager.fill < 1 && ufoManager.duration - ufoManager.age > fourSeconds;
            const Enemy* protectedUfo = nullptr;
            for (const auto& object : enemies) {
                const auto& enemy = *object;
                if (!enemy.active) continue;
                if (waitingForUfoFill && enemy.isUfo && enemy.id == ufoManager.enemyId)
                    protectedUfo = &enemy;
                else if (!enemy.hidden && !enemy.controller && !enemy.invincible && enemy.life > 0)
                    out.target({enemy.x, enemy.y}, enemy.hitWidth * .5f);
                if (!(enemy.flags & (2 | 32 | 0x2000000)) && !enemy.bodyImmunityTicks && enemy.bodyWidth > 0) {
                    // Enemy body contact uses the SHT radius rather than the bullet radius.
                    Hazard body;
                    body.shape = Shape::BodyCircle;
                    body.position = {enemy.x, enemy.y};
                    body.radius = enemy.bodyWidth * .5f;
                    body.densityScale = 0;
                    out.add(body);
                }
            }
            if (protectedUfo)
                out.holdFire = world.targetCount == 0 || th12ShotRisksUfo(pilot, shot, *protectedUfo);
            for (const auto* object : laserManager.ordered()) {
                const auto& laser = object->state;
                if (laser.phase == laser::Phase::Removed || laser.phase == laser::Phase::Retiring) continue;
                if (laser.kind == laser::Kind::Curve) {
                    float total = 0;
                    for (std::size_t i = 0; i + 1 < laser.nodes.size(); ++i) {
                        const auto& node = laser.nodes[i];
                        total += node.speed;
                        if (total < 16) continue;
                        out.laser({node.position.x + std::cos(node.angle) * node.speed * .5f,
                                   node.position.y + std::sin(node.angle) * node.speed * .5f},
                                  node.angle, node.speed, laser.width * .5f);
                    }
                    continue;
                }
                const bool moving = laser.kind == laser::Kind::Moving;
                if (laser.length <= 16 || (moving && laser.width <= 3) ||
                    (!moving && laser.phase != laser::Phase::Active && laser.phase != laser::Phase::Growing)) continue;
                const float width = laser.width < 32 ? laser.width * .5f :
                    laser.width - (laser.width + 16) / (moving ? 2.f : 3.f);
                const float offset = moving ? laser.length * .1f : 0;
                out.laser({laser.position.x + std::cos(laser.angle) * offset,
                           laser.position.y + std::sin(laser.angle) * offset}, laser.angle,
                          laser.length * (moving ? .8f : 1.f), width,
                          moving ? Vec2{laser.velocity.x, laser.velocity.y} : Vec2{});
            }
            const auto& inventory = ufoManager.inventory;
            const int desired = aiSeat.ufoMode == 1 && inventory.count == 2 &&
                inventory.colors[0] == inventory.colors[1] &&
                ufoManager.phase != ufo_system::Phase::Active ? inventory.colors[0] : 0;
            const auto pickup = item_system::PlayerView::native(pilot.character, {world.player.position.x, world.player.position.y});
            const Vec2 pickupSize{pickup.pickupHalfWidth, pickup.pickupHalfHeight};
            constexpr auto tokenBegin = item_system::Manager::ordinaryCapacity;
            constexpr auto tokenEnd = tokenBegin + item_system::Manager::tokenCapacity;
            constexpr int blue = 2;
            const int horizon = std::max(aiSeat.settings.horizon, aiSeat.settings.actionFrames);
            float nearestToken = std::numeric_limits<float>::infinity();
            auto selectedToken = tokenEnd;
            for (auto i = tokenBegin; desired && i < tokenEnd; ++i) {
                const auto& item = itemManager.entities[i];
                if (item.state != item_system::State::Token) continue;
                const int color = (item.type - 10) % 3 + 1;
                if (color != desired || (color == blue && item.type >= 13)) continue;
                const float dx = item.position.x - world.player.position.x, dy = item.position.y - world.player.position.y;
                const float distance = dx * dx + dy * dy;
                // A changing token freezes in pickup range. Recheck its actual color on the next input.
                if (distance < nearestToken) {
                    nearestToken = distance;
                    selectedToken = i;
                }
            }
            for (auto i = tokenBegin; i < tokenEnd; ++i) {
                const auto& item = itemManager.entities[i];
                if (item.state != item_system::State::Token) continue;
                auto track = predictTh12Token(item, rate, pickupSize, horizon);
                if (i == selectedToken) {
                    out.collectionTarget = track;
                    world.collectionTarget = &out.collectionTarget;
                    continue;
                }
                track.halfSize = {pickupSize.x + .25f, pickupSize.y + .25f};
                // Staying outside the color freeze range is a preference, not another pickup wall.
                if (selectedToken == tokenEnd && desired && desired != blue && item.type >= 13) track.waitRadius = 60;
                out.avoidCollection(track);
            }
            for (const auto& item : itemManager.entities) {
                if (item.state != item_system::State::Falling) continue;
                if (item.recipient >= 0 && unsigned(item.recipient) != seat) continue;
                const float value = item.type == int(item_system::Kind::LargePower) ? 2.f :
                    item.type == int(item_system::Kind::Point) ? .5f : 1.f;
                out.pickup({item.position.x, item.position.y}, {item.velocity.x, item.velocity.y}, value);
            }
            return true;
        });
}

} // namespace eagler::ai::online
