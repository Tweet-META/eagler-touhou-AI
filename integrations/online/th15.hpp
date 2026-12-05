#pragma once

#include "Seat.hpp"
#include "../game/EnemyCollision.hpp"
#include "../game/GameBattle.hpp"
#include "../game/MultiplayerPilot.hpp"

namespace eagler::ai::online {

inline bool th15ActiveGraze = true;

extern "C" EMSCRIPTEN_KEEPALIVE void eagler_ai_graze_mode(int value) {
    const bool enabled = value != 0;
    if (th15ActiveGraze != enabled) aiSeat.reset();
    th15ActiveGraze = enabled;
}

struct Th15GrazeCandidates {
    struct Candidate {
        GrazeTarget target;
        Vec2 impactExtent{};
        float rank = 0, gap = 0, progress = 0, speedWeight = 0;
        bool canFollow = false;
        unsigned nearby = 0;
    };
    static constexpr int dropTime = 45;
    static constexpr int clusterFrame = 8;
    std::array<Candidate, 32> shortlist;
    std::size_t count = 0;

    void add(const th15::BulletScene& scene, unsigned slot, unsigned seat, const Player& pilot,
             Vec2 position, Vec2 velocity, Vec2 hitbox, float rate) {
        const auto& bullet = *scene.manager.state(slot);
        if ((bullet.flags & 0x200) || !std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(velocity.x) || !std::isfinite(velocity.y)) return;

        Candidate candidate;
        auto& target = candidate.target;
        target.position = position;
        target.velocity = velocity;
        target.circular = bullet.flags & 16;
        const auto playerHalf = *pilot.boxHalfSize;
        const Vec2 separation{pilot.position.x - position.x, pilot.position.y - position.y};
        constexpr float searchBeyondGraze = 42;
        if (target.circular) {
            const float playerRadius = *pilot.orthogonalCircleRadius;
            const float reach = std::max(40.f, hitbox.x / 2.5f) + playerRadius;
            const float broadReach = reach + hitbox.x + searchBeyondGraze;
            if (std::abs(separation.x) > broadReach || std::abs(separation.y) > broadReach) return;
            const float outer = std::hypot(reach, hitbox.x);
            const float inner = std::hypot(playerRadius, hitbox.x);
            target.extent = {outer - 2, outer - 2};
            candidate.impactExtent = {inner + 6, inner + 6};
        } else {
            target.extent = {22 + playerHalf.x, 22 + playerHalf.y};
            candidate.impactExtent = {hitbox.x * .5f + playerHalf.x + 6, hitbox.y * .5f + playerHalf.y + 6};
        }
        if (target.extent.x <= candidate.impactExtent.x && target.extent.y <= candidate.impactExtent.y) return;

        if (std::abs(separation.x) > target.extent.x + searchBeyondGraze ||
            std::abs(separation.y) > target.extent.y + searchBeyondGraze) return;
        candidate.gap = target.gap(pilot.position, 0);
        if (candidate.gap > searchBeyondGraze) return;

        const float followSpeed = std::min(2.2f, pilot.slowSpeed * .95f);
        const float speed2 = velocity.x * velocity.x + velocity.y * velocity.y;
        const float followSpeed2 = followSpeed * followSpeed;
        candidate.speedWeight = followSpeed2 / std::max(.01f, followSpeed2 + speed2);
        const bool pendingTransform = bullet.transform_index < 0 ||
            (bullet.transform_index < int(bullet.transforms.size()) && bullet.transforms[bullet.transform_index].type);
        constexpr unsigned changingMotion = 1u | 4u | 8u | 16u | 64u | 0x100u | 0x1000u | 0x20000u | 0x80000u | 0x200000u | 0x400000u;
        const bool steady = !pendingTransform && !(bullet.transform_flags & changingMotion);
        candidate.progress = std::clamp(scene.ai_graze_duration(slot, seat), 0.f, float(dropTime));
        if (candidate.progress < dropTime) {
            const float tickRate = rate > .99f && rate < 1.01f ? 1.f : rate;
            target.framesToDrop = int(std::clamp(std::ceil((dropTime - candidate.progress) / tickRate), 1.f, float(dropTime + 1)));
        }
        candidate.canFollow = steady && target.framesToDrop > 0 && followSpeed2 > 0 && speed2 <= followSpeed2;
        target.firstGraze = candidate.progress == 0;
        target.dwellReward = .05f;
        if (target.framesToDrop > 0) {
            target.dwellReward += (.14f + .28f * candidate.progress / dropTime) * candidate.speedWeight * (steady ? 1.f : .45f);
        }
        candidate.rank = (target.framesToDrop > 0 ? 1.f + candidate.progress / dropTime : 0.f)
            + candidate.speedWeight - candidate.gap / searchBeyondGraze;

        const auto byLowestRank = [](const Candidate& a, const Candidate& b) { return a.rank > b.rank; };
        if (count == shortlist.size()) {
            if (candidate.rank <= shortlist.front().rank) return;
            std::pop_heap(shortlist.begin(), shortlist.end(), byLowestRank);
            --count;
        }
        shortlist[count++] = candidate;
        std::push_heap(shortlist.begin(), shortlist.begin() + count, byLowestRank);
    }

    void apply(Snapshot& out) {
        const auto player = out.world.player.position;
        for (std::size_t i = 0; i < count; ++i) {
            auto& candidate = shortlist[i];
            const auto& target = candidate.target;
            const Vec2 center{target.position.x + target.velocity.x * clusterFrame,
                              target.position.y + target.velocity.y * clusterFrame};
            const Vec2 direction{player.x - center.x, player.y - center.y};
            const Vec2 unit{direction.x / target.extent.x, direction.y / target.extent.y};
            const float extentFraction = target.circular ? std::hypot(unit.x, unit.y) : std::max(std::abs(unit.x), std::abs(unit.y));
            const Vec2 anchor = extentFraction > .01f
                ? Vec2{center.x + direction.x * .82f / extentFraction, center.y + direction.y * .82f / extentFraction}
                : Vec2{center.x, center.y + target.extent.y * .82f};
            if (anchor.x < out.world.bounds.left || anchor.x > out.world.bounds.right ||
                anchor.y < out.world.bounds.top || anchor.y > out.world.bounds.bottom) continue;
            for (std::size_t j = 0; j < count; ++j) {
                if (i == j) continue;
                const auto& other = shortlist[j];
                if (!other.target.contains(anchor, clusterFrame)) continue;
                const float dx = anchor.x - (other.target.position.x + other.target.velocity.x * clusterFrame);
                const float dy = anchor.y - (other.target.position.y + other.target.velocity.y * clusterFrame);
                const bool tooClose = other.target.circular ? dx * dx + dy * dy <= other.impactExtent.x * other.impactExtent.x
                    : std::abs(dx) <= other.impactExtent.x && std::abs(dy) <= other.impactExtent.y;
                if (!tooClose) ++candidate.nearby;
            }
            candidate.rank += .24f * float(std::min(5u, candidate.nearby));
        }
        std::sort(shortlist.begin(), shortlist.begin() + count,
                  [](const Candidate& a, const Candidate& b) { return a.rank > b.rank; });
        bool following = false;
        for (std::size_t i = 0; i < std::min(count, out.grazeTargets.size()); ++i) {
            auto& candidate = shortlist[i];
            if (!following && candidate.canFollow && (candidate.nearby > 0 || candidate.progress >= 12 || candidate.gap <= 14)) {
                candidate.target.approachWeight = .10f + .022f * float(std::min(5u, candidate.nearby)) + candidate.progress * .002f;
                following = true;
            }
            out.grazeTargets[out.world.grazeTargetCount++] = candidate.target;
        }
    }
};

inline void captureTh15(Netplay::FrameInput& input, th15::GameBattle& game, const th15::AnmManager& animations,
                        unsigned seat, unsigned frame, unsigned stage, bool playing) {
    const auto* local = game.mp_enabled && seat < game.mp_options.seat_count ? game.pilots[seat].get() : nullptr;
    const bool flipped = local && local->player && local->player->motion.flip_vertical_step;
    const Buttons buttons = flipped ? Buttons{32, 16, 64, 128, 8} : Buttons{16, 32, 64, 128, 8};
    aiSeat.capture(input, buttons, seat, frame, stage, playing && game.mp_enabled,
        [&](Snapshot& out) {
            if (seat >= game.mp_options.seat_count || !game.pilots[seat] ||
                !game.bullet_scene || !game.laser_scene || !game.items) return false;
            auto& pilot = *game.pilots[seat];
            if (!pilot.alive() || pilot.player->life.state != 1) return false;
            const auto& player = *pilot.player;
            const auto& motion = player.motion;
            const float rate = game.bullet_scene->manager.context.rate;
            const bool enlarged = motion.behavior_flags & 16;
            const float scale = enlarged ? motion.enlargement : 1.f;
            auto& world = out.world;
            world.bounds = {-184, 32, 184, 432};
            world.goal = {0, 368};
            world.player.position = {motion.position.x, motion.position.y};
            world.player.boxHalfSize = Vec2{player.frame.bounds.hit_half_size.x * scale,
                                            player.frame.bounds.hit_half_size.y * scale};
            world.player.laserBoxHalfSize = Vec2{player.frame.bounds.hit_half_size.x,
                                                 player.frame.bounds.hit_half_size.y};
            world.player.orthogonalCircleRadius = player.resource.header.hitbox *
                (enlarged ? scale * 3.6f : 1.f);
            const auto stepSpeed = [&](int speed) { return th15::truncate_int(float(speed) * rate) / 128.f; };
            const bool canFocus = player.frame.input_age.current >= 3 && game.enemy_world.enemy_count != 0;
            world.player.fastSpeed = stepSpeed(motion.normal_speed);
            world.player.slowSpeed = stepSpeed(canFocus ? motion.focus_speed : motion.normal_speed);
            world.player.diagonalSpeeds = Vec2{stepSpeed(motion.normal_diagonal_speed),
                stepSpeed(canFocus ? motion.focus_diagonal_speed : motion.normal_diagonal_speed)};
            world.player.invulnerableFrames = std::max(0, player.life.invulnerability.current - 1);
            out.canBomb = pilot.session.bombs > 0 && pilot.allow_bomb() && !player.life.invulnerability.current;
            constexpr unsigned transferBlocked = 4 | 0x70 | 0x4000 | 0x10000;
            const bool canRescue = pilot.session.extra_lives > 0 && !(game.frame_state().game_flags & transferBlocked);
            for (unsigned other = 0; other < game.mp_options.seat_count; ++other) {
                const auto* peer = game.pilots[other].get();
                if (other == seat || !peer || !peer->player) continue;
                const auto& position = peer->player->motion.position;
                if (peer->ghost && canRescue) out.rescue({position.x, position.y});
                if (!out.teammate && peer->alive()) out.teammate = Vec2{position.x, position.y};
            }
            Th15GrazeCandidates graze;
            constexpr int chapterGrazeGoal = 300;
            const bool wantsGraze = th15ActiveGraze && game.score.graze_chapter < chapterGrazeGoal && !out.rescueTarget &&
                player.life.invulnerability.current <= 0 &&
                !player.frame.collision.bomb_active && rate > 0 && std::isfinite(rate) &&
                std::abs(motion.external_velocity.x) < .01f && std::abs(motion.external_velocity.y) < .01f;
            const auto& bullets = game.bullet_scene->manager;
            for (auto slot = bullets.first_active(); slot != bullets.none; slot = bullets.next_active(slot)) {
                const auto& bullet = *bullets.state(slot);
                if (bullet.phase != 1 || !(bullet.flags & 2)) continue;
                const auto& motion = bullet.motion;
                const Vec2 position{motion.position.x, motion.position.y};
                const Vec2 velocity{motion.velocity.x * rate, motion.velocity.y * rate};
                const float scale = bullet.flags & 64 ? bullet.scale : 1.f;
                if (wantsGraze) graze.add(*game.bullet_scene, slot, seat, world.player, position, velocity,
                                          {bullet.hitbox.x * scale, bullet.hitbox.y * scale}, rate);
                if (bullet.flags & 16) out.circle(position, bullet.hitbox.x * scale, velocity);
                else out.box(position, {bullet.hitbox.x * scale * .5f, bullet.hitbox.y * scale * .5f}, velocity);
            }
            if (wantsGraze) graze.apply(out);
            auto& lasers = *game.laser_scene;
            lasers.manager.each([&](const th15::LaserObject& laser) {
                if (laser.state == 1 || (laser.flags & 14)) return;
                if (const auto* curve = lasers.curve_motion(laser.id)) {
                    float traveled = 0;
                    for (std::size_t i = 0; i + 1 < curve->points.size(); ++i) {
                        const auto& point = curve->points[i];
                        traveled += point.speed;
                        if (traveled < 16) continue;
                        out.laser({point.position.x + std::cos(point.angle) * point.speed * .5f,
                                   point.position.y + std::sin(point.angle) * point.speed * .5f},
                                  point.angle, point.speed, curve->width * .5f);
                    }
                } else if (const auto* moving = lasers.moving_motion(laser.id)) {
                    if (moving->length <= 16 || moving->width <= 3) return;
                    const bool full = lasers.ai_moving_full_length(laser);
                    const float offset = full ? 0.f : moving->length * .1f;
                    const float width = moving->width < 32 ? moving->width * .5f :
                        moving->width - (moving->width + 16) * .5f;
                    out.laser({moving->position.x + std::cos(moving->angle) * offset,
                               moving->position.y + std::sin(moving->angle) * offset}, moving->angle,
                              moving->length * (full ? 1.f : .8f), width,
                              {moving->velocity.x * rate, moving->velocity.y * rate});
                } else if (const auto* stationary = lasers.stationary_motion(laser.id)) {
                    if ((laser.state != 2 && laser.state != 4) || stationary->length <= 16) return;
                    const float width = stationary->width < 32 ? stationary->width * .5f :
                        stationary->width - (stationary->width + 16) / 3.f;
                    out.laser({stationary->position.x, stationary->position.y}, stationary->angle,
                              stationary->length * .9f, width);
                }
            });
            if (const auto* boss = game.enemy_world.boss) {
                out.boss = true;
                out.target({boss->motion.position.x, boss->motion.position.y}, 16);
            }
            for (const auto* enemy : game.enemy_world.enemies) {
                if (!enemy) continue;
                if (!(enemy->flags & 0x31) && enemy->life > 0 && enemy->collision_timer.current <= 0)
                    out.target({enemy->motion.position.x, enemy->motion.position.y}, enemy->hitbox.x * .5f);
                if ((enemy->flags & 0x4000022) || enemy->invulnerability_timer.current > 0) continue;
                const auto shape = th15::enemy_contact_shape(*enemy, animations.registry.find(enemy->animation_handles[0]));
                const Vec2 origin{shape.position.x, shape.position.y};
                if (shape.rectangle) out.laser(origin, shape.angle, shape.length, shape.width);
                else out.circle(origin, shape.radius, {}, 0);
            }
            const auto& items = *game.items;
            for (unsigned id = 1; id <= th15::ItemManager::ordinary_count; ++id) {
                const auto& item = items.find(id)->state;
                if (item.state != 2) continue;
                const int owner = game.mp_item_targets[id - 1];
                if (owner >= 0 && unsigned(owner) != seat) continue;
                const auto kind = static_cast<th15::ItemKind>(item.kind);
                const float value = kind == th15::ItemKind::Point ? .5f :
                    kind == th15::ItemKind::LargePower ? 2.f : 1.f;
                out.pickup({item.position.x, item.position.y}, {item.velocity.x, item.velocity.y}, value);
            }
            return true;
        });
}

} // namespace eagler::ai::online
