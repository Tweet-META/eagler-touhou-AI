#pragma once

#include "Seat.hpp"
#include "../game/GameState.hpp"
#include "../game/LaserWorld.hpp"
#include <limits>

namespace eagler::ai::online {

extern "C" EMSCRIPTEN_KEEPALIVE void eagler_ai_ufo_mode(int value) {
    value = std::clamp(value, 0, 1);
    if (aiSeat.ufoMode != value) aiSeat.reset();
    aiSeat.ufoMode = value;
}

inline void captureTh12(Netplay::FrameInput& input, unsigned seat, unsigned captureFrame,
                        bool playing) {
    using namespace th12;
    using namespace th12::multiplayer;
    aiSeat.capture(input, {16, 32, 64, 128}, seat, captureFrame, unsigned(stageNumber), playing,
        [&](Snapshot& out) {
            if (seat >= options.count) return false;
            const auto& pilot = pilots[seat];
            if (pilot.ghost || pilot.playerState != 1) return false;
            const auto& shot = loadouts[pilot.character * 2 + pilot.shot];
            const float half = eb::playerHitboxes[pilot.character] * .5f;
            const float rate = gameSpeed;
            const float speedScale = pilot.playerBomb.speedMultiplier * rate;
            auto& world = out.world;
            world.bounds = {-184, 32, 184, 432};
            world.goal = {0, 368};
            world.player.position = {pilot.px / 128.f, pilot.py / 128.f};
            world.player.boxHalfSize = Vec2{half, half};
            world.player.orthogonalCircleRadius = eb::playerHitboxes[pilot.character];
            world.player.orthogonalBodyRadius = shot.hit;
            world.player.fastSpeed = shot.speed * speedScale;
            world.player.slowSpeed = shot.focus * speedScale;
            world.player.invulnerableFrames = std::max(0, pilot.invuln - 1);
            out.canBomb = !options.challenge && pilot.resources.bombs > 0 &&
                          !pilot.playerBomb.active && !pilot.invuln && !(pilot.playerFlags & 2u);
            for (unsigned other = 0; other < options.count; ++other) {
                const auto& peer = pilots[other];
                if (other != seat && !peer.ghost && peer.playerState == 1) {
                    out.teammate = Vec2{peer.px / 128.f, peer.py / 128.f};
                    break;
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
            for (const auto& object : enemies) {
                const auto& enemy = *object;
                if (!enemy.active) continue;
                out.boss |= enemy.boss;
                if (!enemy.hidden && !enemy.controller && !enemy.invincible && enemy.life > 0)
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
            float nearestToken = std::numeric_limits<float>::infinity();
            uint32_t selectedToken = 0;
            for (size_t i = item_system::Manager::ordinaryCapacity;
                 i < item_system::Manager::ordinaryCapacity + item_system::Manager::tokenCapacity; ++i) {
                const auto& item = itemManager.entities[i];
                if (item.state != item_system::State::Token || !desired) continue;
                const int color = (item.type - 10) % 3 + 1;
                const bool changing = item.type >= 13;
                const float dx = item.position.x - world.player.position.x, dy = item.position.y - world.player.position.y;
                const float distance = dx * dx + dy * dy;
                // Nearby changing tokens pause their color clock. A distant
                // target must retain its color across the decision window.
                const bool freezesColor = std::abs(dx) + std::abs(item.velocity.x * rate) <= pickup.nearHalfWidth &&
                    std::abs(dy) + std::abs(item.velocity.y * rate) <= pickup.nearHalfHeight;
                const bool stable = !changing || freezesColor ||
                    item.colorElapsed + rate * (aiSeat.settings.horizon + aiSeat.delay.frames() + aiSeat.settings.actionFrames) < 150;
                if (color == desired && (desired != 2 || !changing) && stable && distance < nearestToken) {
                    nearestToken = distance;
                    selectedToken = item.id;
                }
            }
            for (const auto& item : itemManager.entities) {
                if (item.state != item_system::State::Falling && item.state != item_system::State::Token) continue;
                if (item.state == item_system::State::Token) {
                    const Vec2 center{item.position.x, item.position.y};
                    const Vec2 velocity{item.velocity.x * rate, item.velocity.y * rate};
                    const int color = (item.type - 10) % 3 + 1;
                    const bool changing = item.type >= 13;
                    if (selectedToken && item.id == selectedToken) {
                        out.systemGoal = center;
                    } else {
                        const bool waitForColor = desired && desired != 2 && changing && color != desired;
                        const float half = waitForColor ? 61.f : std::max(pickup.pickupHalfWidth, pickup.pickupHalfHeight) + 2.f;
                        out.avoidCollection(center, velocity, {half, half});
                    }
                    continue;
                }
                if (item.recipient >= 0 && unsigned(item.recipient) != seat) continue;
                const float value = item.type == int(item_system::Kind::LargePower) ? 2.f :
                    item.type == int(item_system::Kind::Point) ? .5f : 1.f;
                out.pickup({item.position.x, item.position.y}, {item.velocity.x, item.velocity.y}, value);
            }
            return true;
        });
}

} // namespace eagler::ai::online
