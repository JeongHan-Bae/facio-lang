#pragma once

#include <array>
#include <cstdint>

namespace breakout_reference {

struct State {
    std::int32_t x;
    std::int32_t y;
    std::int32_t vx;
    std::int32_t vy;
    std::array<std::int32_t, 50> bricks;
};

// Independent exact point-by-point oracle for the brick region. Callers keep
// the ball away from screen walls and the paddle and use velocities divisible
// by four for the compared tick.
void advance_bricks_one_tick(State& state);

struct GameState {
    std::int32_t x = 320 * 256;
    std::int32_t y = 360 * 256;
    std::int32_t vx = 3 * 256;
    std::int32_t vy = -4 * 256;
    std::int32_t paddle_x = 272 * 256;
    std::int32_t frame_id = 0;
    std::int32_t status = 0;
    std::int32_t score = 0;
    std::array<std::int32_t, 50> bricks{};

    GameState();
    void tick(std::int32_t direction);
    [[nodiscard]] std::array<std::int32_t, 74> frame() const;
};

} // namespace breakout_reference
