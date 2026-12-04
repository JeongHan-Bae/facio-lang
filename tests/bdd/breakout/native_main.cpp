#include <jh/test/cucumber/cucumber.hpp>

#include <subleq/runtime/machine.hpp>
#include "json_program.hpp"
#include "breakout_physics.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>

namespace breakout_bdd {
namespace cucumber = jh::test::cucumber;
using subleq::Cell;
using subleq::runtime::Machine;
using subleq::runtime::Status;
using Frame = std::vector<Cell>;

struct Suite {
    subleq::ProgramImage image;
    std::uint32_t frame_base = 0;

    Suite() {
        std::ifstream input(SUBLEQ_BREAKOUT_BDD_IMAGE);
        if (!input) throw std::runtime_error("Breakout BDD image is missing");
        image = subleq::runtime::adapters::read_program(input);
        const auto found = std::ranges::find_if(image.exports,
            [](const subleq::ExportDescriptor& item) { return item.name == "frame"; });
        if (found == image.exports.end() || found->length != 74)
            throw std::runtime_error("Breakout Frame export is invalid");
        frame_base = found->address;
    }
};

class Steps {
    Suite& suite_;
    Machine machine_;
    std::optional<subleq::ProgramImage> scenario_;
    std::optional<Frame> observed_;
    bool invariants_ = true;
    bool full_game_matches_ = false;
    bool full_game_halted_ = false;
    int full_game_ticks_ = 0;

    static std::optional<Cell> cell(std::int64_t value) {
        if (value < std::numeric_limits<Cell>::min() ||
            value > std::numeric_limits<Cell>::max()) return std::nullopt;
        return static_cast<Cell>(value);
    }

    std::optional<Status> run_event() {
        for (std::size_t call = 0; call < 10'000; ++call) {
            const auto step = machine_.run(100'000);
            if (!step) return std::nullopt;
            if (step->status == Status::budget_exhausted) continue;
            return step->status;
        }
        return std::nullopt;
    }

    std::optional<Frame> frame() const {
        const auto published = machine_.published_frame();
        if (!published || published->size() != 1 ||
            published->front().name != "frame" ||
            published->front().values.size() != 74) return std::nullopt;
        return published->front().values;
    }

    bool initialize() {
        scenario_.reset();
        observed_.reset();
        invariants_ = true;
        return machine_.load(suite_.image).has_value() &&
               machine_.submit_inputs({{"direction", {0}}}).has_value() &&
               run_event() == Status::frame_ready && frame().has_value();
    }

    bool prepare_snapshot() {
        if (!initialize()) return false;
        scenario_ = suite_.image;
        scenario_->image = machine_.memory().copy();
        scenario_->entry_point = machine_.pc();
        return true;
    }

    bool reload_snapshot() {
        return scenario_ && machine_.load(*scenario_).has_value();
    }

    bool observe_tick(Cell direction) {
        if (!machine_.submit_inputs({{"direction", {direction}}})) return false;
        if (run_event() != Status::frame_ready) return false;
        observed_ = frame();
        return observed_.has_value();
    }

public:
    explicit Steps(Suite& suite) : suite_(suite) {}

    void compiled(cucumber::StepContext& context) const {
        context.expect(suite_.image.memory_cells > 0 && suite_.frame_base > 0,
                       "one real compiler-generated image is available to the suite");
    }
    void initial(cucumber::StepContext& context) {
        context.expect(initialize(), "initial complete Frame is published");
    }
    void full_game(cucumber::StepContext& context) {
        full_game_matches_ = false;
        full_game_halted_ = false;
        full_game_ticks_ = 0;
        if (!initialize()) {
            context.expect(false, "default compiled game publishes its initial Frame");
            return;
        }
        breakout_reference::GameState oracle;
        const auto initial_frame = frame();
        if (!initial_frame || !std::ranges::equal(*initial_frame, oracle.frame())) {
            context.expect(false, "initial Frame matches independent integer physics");
            return;
        }
        for (int tick_number = 1; tick_number <= 300 && oracle.status == 0;
             ++tick_number) {
            oracle.tick(0);
            if (!observe_tick(0) ||
                !std::ranges::equal(*observed_, oracle.frame())) {
                context.expect(false, "complete Frame disagrees at tick " +
                                      std::to_string(tick_number));
                return;
            }
            full_game_ticks_ = tick_number;
        }
        full_game_matches_ = full_game_ticks_ > 51 && oracle.status == 2;
        if (full_game_matches_) full_game_halted_ = run_event() == Status::halted;
    }
    void full_game_frames(cucumber::StepContext& context) const {
        context.expect(full_game_matches_,
                       "every default Frame matches the independent physics oracle through LOSE");
    }
    void full_game_halt(cucumber::StepContext& context) const {
        context.expect(full_game_matches_ && full_game_halted_,
                       "the default terminal Frame is followed by HALT");
    }
    void paddle_start(std::int64_t position, cucumber::StepContext& context) {
        const auto value = cell(position);
        if (!value || !prepare_snapshot()) {
            context.expect(false, "paddle fixture has a valid initial machine state");
            return;
        }
        scenario_->image[suite_.frame_base + 16] = *value;
        context.expect(reload_snapshot(), "paddle fixture resumes compiled game code");
    }
    void ball_start(std::int64_t x, std::int64_t y, std::int64_t vx,
                    std::int64_t vy, cucumber::StepContext& context) {
        const auto px = cell(x), py = cell(y), sx = cell(vx), sy = cell(vy);
        if (!px || !py || !sx || !sy || !prepare_snapshot()) {
            context.expect(false, "ball fixture has a valid initial machine state");
            return;
        }
        const auto base = suite_.frame_base;
        scenario_->image[base + 11] = *px;
        scenario_->image[base + 12] = *py;
        scenario_->image[base + 13] = *sx;
        scenario_->image[base + 14] = *sy;
        context.expect(reload_snapshot(), "ball fixture resumes compiled game code");
    }
    void only_brick(std::int64_t index, cucumber::StepContext& context) {
        if (!scenario_ || index < 0 || index >= 50) {
            context.expect(false, "brick fixture needs a valid compiled snapshot and brick index");
            return;
        }
        const auto base = suite_.frame_base;
        for (std::size_t brick = 0; brick < 50; ++brick)
            scenario_->image[base + 24 + brick] = brick == static_cast<std::size_t>(index) ? 1 : 0;
        scenario_->image[base + 22] = 490;
        scenario_->image[base + 23] = 1;
        context.expect(reload_snapshot(), "one live brick state resumes compiled game code");
    }
    void tick(std::int64_t direction, cucumber::StepContext& context) {
        const auto value = cell(direction);
        context.expect(value && observe_tick(*value), "one game tick publishes a Frame");
    }
    void neutral_ticks(std::int64_t count, cucumber::StepContext& context) {
        if (count < 0 || count > 1000) {
            context.expect(false, "tick count is bounded");
            return;
        }
        for (std::int64_t tick_number = 0; tick_number < count; ++tick_number) {
            if (!observe_tick(0)) {
                context.expect(false, "neutral tick publishes a complete Frame");
                return;
            }
            const auto& values = *observed_;
            const auto live = std::count(values.begin() + 24, values.end(), Cell{1});
            invariants_ &= std::ranges::all_of(values.begin() + 24, values.end(),
                                               [](Cell item) { return item == 0 || item == 1; }) &&
                           values[23] == live && values[22] == 10 * (50 - live);
        }
    }
    void paddle_and_ball(std::int64_t paddle, cucumber::StepContext& context) const {
        context.expect(observed_ && (*observed_)[16] == paddle &&
                       (*observed_)[11] == 82688 && (*observed_)[12] == 91136,
                       "feature-specified paddle and ball positions match");
    }
    void paddle_x(std::int64_t expected, cucumber::StepContext& context) const {
        context.expect(observed_ && (*observed_)[16] == expected,
                       "paddle position matches the feature expectation");
    }
    void frame_id(std::int64_t expected, cucumber::StepContext& context) const {
        context.expect(observed_ && (*observed_)[20] == expected,
                       "published Frame has the feature-specified id");
    }
    void ball_full(std::int64_t x, std::int64_t y, std::int64_t vx,
                   std::int64_t vy, cucumber::StepContext& context) const {
        context.expect(observed_ && (*observed_)[11] == x && (*observed_)[12] == y &&
                       (*observed_)[13] == vx && (*observed_)[14] == vy,
                       "ball position and velocity match the feature expectation");
    }
    void paddle_bounce(std::int64_t vx, std::int64_t vy,
                       cucumber::StepContext& context) const {
        context.expect(observed_ && (*observed_)[13] == vx &&
                       (*observed_)[14] == vy && (*observed_)[12] < 444 * 256,
                       "paddle contact publishes the expected upward speed");
    }
    void brick_gone(std::int64_t brick, std::int64_t score, std::int64_t remaining,
                    cucumber::StepContext& context) const {
        context.expect(observed_ && brick >= 0 && brick < 50 &&
                       (*observed_)[24 + brick] == 0 && (*observed_)[22] == score &&
                       (*observed_)[23] == remaining,
                       "feature-specified brick, score and remaining count match");
    }
    void invariant(cucumber::StepContext& context) const {
        context.expect(invariants_, "all ticks preserve brick and score invariants");
    }
    void neighboring_bricks(cucumber::StepContext& context) const {
        context.expect(observed_ && (*observed_)[24 + 40] == 1 &&
                       (*observed_)[24 + 41] == 0,
                       "circle sweep selects brick 41 before brick 40");
    }
    void score_remaining(std::int64_t score, std::int64_t remaining,
                         cucumber::StepContext& context) const {
        context.expect(observed_ && (*observed_)[22] == score &&
                       (*observed_)[23] == remaining,
                       "score and live brick count match feature values");
    }
    void win(cucumber::StepContext& context) const {
        context.expect(observed_ && (*observed_)[21] == 1 &&
                       (*observed_)[22] == 500 && (*observed_)[23] == 0,
                       "last brick publishes WIN and final score");
    }
    void lose(cucumber::StepContext& context) const {
        context.expect(observed_ && (*observed_)[21] == 2 &&
                       (*observed_)[22] == 0 && (*observed_)[23] == 50,
                       "ball below the board publishes LOSE with intact bricks");
    }
    void final_halt(cucumber::StepContext& context) {
        const auto published = machine_.published_frame();
        context.expect(run_event() == Status::halted &&
                       machine_.published_frame() == published,
                       "final Frame is followed by halt without publication");
        const auto repeated = machine_.run(1);
        context.expect(!repeated &&
                       repeated.error() == subleq::runtime::MachineError::not_resumable,
                       "halt remains terminal");
    }
};

using Definition = cucumber::StepDefinition<
    Steps,
    cucumber::Given<"the suite has one compiler-generated Breakout Program Image", &Steps::compiled>,
    cucumber::When<"neutral input advances the default game against the independent physics oracle", &Steps::full_game>,
    cucumber::Then<"every published Frame agrees with the oracle through LOSE", &Steps::full_game_frames>,
    cucumber::Then<"the terminal Frame is followed by HALT", &Steps::full_game_halt>,
    cucumber::Given<"the default initial Frame has been published", &Steps::initial>,
    cucumber::Given<"the initial Frame is resumed with paddle x <int>", &Steps::paddle_start>,
    cucumber::Given<"the initial Frame is resumed with ball x <int>, y <int>, vx <int>, vy <int>", &Steps::ball_start>,
    cucumber::Given<"only brick <int> remains alive", &Steps::only_brick>,
    cucumber::When<"one tick runs with direction <int>", &Steps::tick>,
    cucumber::When<"<int> ticks run with neutral direction", &Steps::neutral_ticks>,
    cucumber::Then<"the paddle x is <int> and the ball is at x 82688, y 91136", &Steps::paddle_and_ball>,
    cucumber::Then<"the paddle x is <int>", &Steps::paddle_x>,
    cucumber::Then<"the published frame id is <int>", &Steps::frame_id>,
    cucumber::Then<"the ball is at x <int>, y <int> with vx <int>, vy <int>", &Steps::ball_full>,
    cucumber::Then<"the ball rebounds above the paddle with vx <int>, vy <int>", &Steps::paddle_bounce>,
    cucumber::Then<"brick <int> is gone, score is <int>, and <int> bricks remain", &Steps::brick_gone>,
    cucumber::Then<"all brick counts and scores remained consistent", &Steps::invariant>,
    cucumber::Then<"brick 40 remains and brick 41 is gone", &Steps::neighboring_bricks>,
    cucumber::Then<"score is <int> with <int> bricks remaining", &Steps::score_remaining>,
    cucumber::Then<"score is <int> and remaining bricks is <int>", &Steps::score_remaining>,
    cucumber::Then<"WIN is published with score 500 and no bricks remaining", &Steps::win>,
    cucumber::Then<"LOSE is published with all 50 bricks intact", &Steps::lose>,
    cucumber::Then<"resuming the terminal Frame reaches HALT without another publication", &Steps::final_halt>
>;
} // namespace breakout_bdd

int main() {
    try {
        breakout_bdd::Suite suite;
        const auto report = jh::test::cucumber::run_file<breakout_bdd::Definition>(
            SUBLEQ_BREAKOUT_BDD_FEATURE, suite);
        if (!report) return 1;
        std::cout << jh::test::cucumber::format_report(*report);
        if (report->scenarios.size() != 17) {
            std::cerr << "expected 17 expanded Breakout scenarios\n";
            return 1;
        }
        return report->passed() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Breakout BDD setup error: " << error.what() << '\n';
        return 1;
    }
}
