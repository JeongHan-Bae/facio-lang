#include "breakout_physics.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace breakout_reference {
namespace {
constexpr std::int32_t scale = 256;
constexpr std::int32_t radius = 6 * scale;

bool strictly_inside_circle_of_brick(std::int32_t x, std::int32_t y, int index) {
    const auto row = index / 10;
    const auto column = index % 10;
    const auto left = (20 + column * 60) * scale;
    const auto right = left + 56 * scale;
    const auto top = (40 + row * 24) * scale;
    const auto bottom = top + 18 * scale;
    const auto horizontal = std::max({static_cast<std::int64_t>(left) - x,
                                      std::int64_t{0}, static_cast<std::int64_t>(x) - right});
    const auto vertical = std::max({static_cast<std::int64_t>(top) - y,
                                    std::int64_t{0}, static_cast<std::int64_t>(y) - bottom});
    const auto squared = static_cast<std::uint64_t>(horizontal) * horizontal +
                         static_cast<std::uint64_t>(vertical) * vertical;
    return squared < static_cast<std::uint64_t>(radius) * radius;
}

void advance_axis(State& state, std::int32_t distance, bool horizontal) {
    const auto direction = (distance > 0) - (distance < 0);
    const auto steps = distance < 0 ? -static_cast<std::int64_t>(distance)
                                    : static_cast<std::int64_t>(distance);
    for (std::int64_t step = 0; step < steps; ++step) {
        const auto next_x = state.x + (horizontal ? direction : 0);
        const auto next_y = state.y + (horizontal ? 0 : direction);
        int collision = -1;
        for (int brick = 0; brick < 50; ++brick) {
            if (state.bricks[static_cast<std::size_t>(brick)] == 1 &&
                strictly_inside_circle_of_brick(next_x, next_y, brick)) {
                collision = brick;
                break;
            }
        }
        if (collision >= 0) {
            state.bricks[static_cast<std::size_t>(collision)] = 0;
            if (horizontal) state.vx = -state.vx;
            else state.vy = -state.vy;
            return;
        }
        state.x = next_x;
        state.y = next_y;
    }
}

std::optional<int> first_containing_brick(const GameState& state,
                                           std::int32_t x, std::int32_t y) {
    for (int brick = 0; brick < 50; ++brick)
        if (state.bricks[static_cast<std::size_t>(brick)] == 1 &&
            strictly_inside_circle_of_brick(x, y, brick))
            return brick;
    return std::nullopt;
}

void break_brick(GameState& state, int brick, bool horizontal) {
    state.bricks[static_cast<std::size_t>(brick)] = 0;
    state.score += 10;
    if (horizontal) state.vx = -state.vx;
    else state.vy = -state.vy;
}

void rebound_from_paddle(GameState& state) {
    constexpr auto paddle_top = 450 * scale;
    constexpr auto paddle_width = 96 * scale;
    state.y = paddle_top - radius - 1;
    const auto offset = state.x - (state.paddle_x + paddle_width / 2);
    if (offset < -3 * paddle_width / 10) {
        state.vx = -4 * scale; state.vy = -3 * scale;
    } else if (offset < -paddle_width / 10) {
        state.vx = -3 * scale; state.vy = -4 * scale;
    } else if (offset < paddle_width / 10) {
        state.vx = scale; state.vy = -5 * scale;
    } else if (offset < 3 * paddle_width / 10) {
        state.vx = 3 * scale; state.vy = -4 * scale;
    } else {
        state.vx = 4 * scale; state.vy = -3 * scale;
    }
}

void advance_game_axis(GameState& state, std::int32_t distance, bool horizontal) {
    const auto direction = (distance > 0) - (distance < 0);
    const auto steps = distance < 0 ? -static_cast<std::int64_t>(distance)
                                    : static_cast<std::int64_t>(distance);
    for (std::int64_t step = 0; step < steps; ++step) {
        const auto next_x = state.x + (horizontal ? direction : 0);
        const auto next_y = state.y + (horizontal ? 0 : direction);
        if (const auto brick = first_containing_brick(state, next_x, next_y)) {
            break_brick(state, *brick, horizontal);
            return;
        }
        if (horizontal) {
            if (next_x < radius || next_x > 640 * scale - radius) {
                state.x = std::clamp(next_x, radius, 640 * scale - radius);
                state.vx = -state.vx;
                return;
            }
        } else {
            if (next_y < radius) {
                state.y = radius;
                state.vy = -state.vy;
                return;
            }
            constexpr auto paddle_top = 450 * scale;
            constexpr auto paddle_width = 96 * scale;
            if (direction > 0 && state.y + radius <= paddle_top &&
                next_y + radius > paddle_top &&
                state.x >= state.paddle_x - radius &&
                state.x <= state.paddle_x + paddle_width + radius) {
                rebound_from_paddle(state);
                return;
            }
        }
        state.x = next_x;
        state.y = next_y;
    }
}

std::int32_t substep_distance(std::int32_t velocity, std::int32_t& carry) {
    const auto numerator = static_cast<std::int64_t>(velocity) + carry;
    const auto displacement = static_cast<std::int32_t>(numerator / 4);
    carry = static_cast<std::int32_t>(numerator - 4 * displacement);
    return displacement;
}
} // namespace

void advance_bricks_one_tick(State& state) {
    for (int substep = 0; substep < 4; ++substep) {
        advance_axis(state, state.vx / 4, true);
        advance_axis(state, state.vy / 4, false);
    }
}

GameState::GameState() { bricks.fill(1); }

void GameState::tick(std::int32_t direction) {
    if (status != 0) return;
    constexpr auto width = 96 * scale;
    if (direction < 0) paddle_x -= 5 * scale;
    else if (direction > 0) paddle_x += 5 * scale;
    paddle_x = std::clamp(paddle_x, std::int32_t{0}, std::int32_t{640 * scale - width});

    std::int32_t x_carry = 0;
    std::int32_t y_carry = 0;
    for (int substep = 0; substep < 4; ++substep) {
        const auto old_vx = vx;
        const auto old_vy = vy;
        const auto dx = substep_distance(old_vx, x_carry);
        const auto dy = substep_distance(old_vy, y_carry);
        advance_game_axis(*this, dx, true);
        if (vx != old_vx) x_carry = 0;
        advance_game_axis(*this, dy, false);
        if (vx != old_vx) x_carry = 0;
        if (vy != old_vy) y_carry = 0;
    }
    const auto remaining = std::ranges::count(bricks, std::int32_t{1});
    if (remaining == 0) status = 1;
    else if (y - radius > 480 * scale) status = 2;
    ++frame_id;
}

std::array<std::int32_t, 74> GameState::frame() const {
    std::array<std::int32_t, 74> result{};
    result[0] = scale;
    result[1] = 640 * scale;
    result[2] = 480 * scale;
    result[3] = 5;
    result[4] = 10;
    result[5] = 20 * scale;
    result[6] = 40 * scale;
    result[7] = 60 * scale;
    result[8] = 24 * scale;
    result[9] = 56 * scale;
    result[10] = 18 * scale;
    result[11] = x;
    result[12] = y;
    result[13] = vx;
    result[14] = vy;
    result[15] = radius;
    result[16] = paddle_x;
    result[17] = 450 * scale;
    result[18] = 96 * scale;
    result[19] = 12 * scale;
    result[20] = frame_id;
    result[21] = status;
    result[22] = score;
    result[23] = static_cast<std::int32_t>(std::ranges::count(bricks, std::int32_t{1}));
    std::copy(bricks.begin(), bricks.end(), result.begin() + 24);
    return result;
}

} // namespace breakout_reference
