#include <mog/ITCHParser.hpp>
#include <mog/OrderBook.hpp>
#include <mog/Simulate.hpp>

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

namespace {

using namespace mog;

constexpr std::uint64_t kStepNs = 100'000'000;
constexpr std::uint64_t kMinuteNs = 60'000'000'000;
constexpr std::size_t kStepsPerMinute = kMinuteNs / kStepNs;
constexpr std::size_t kMinutesPerPeriod = 30;
constexpr std::array<std::uint64_t, 2> kStartMinute{9 * 60 + 30, 12 * 60};
constexpr std::array kPeriodName{"Open", "Midday"};
constexpr std::size_t kWindows = kMinutesPerPeriod * kStartMinute.size();
constexpr std::uint64_t kEndNs = (kStartMinute.back() + kMinutesPerPeriod) * kMinuteNs;
constexpr std::uint64_t kDayNs = 24 * 60 * kMinuteNs;
constexpr std::uint64_t kSeeds = 16;
constexpr std::array kSides{Side::buy, Side::sell};
constexpr std::array kSideName{"Bid", "Ask"};

using Shares = std::array<std::uint64_t, kSides.size()>;

struct Step {
    bool eligible = false;
    Shares depth{};
    Shares observed{};
};

struct Window {
    std::size_t eligible_steps = 0;
    Shares observed{};
    Shares simulated_sum{};
};

using Windows = std::array<Window, kWindows>;

struct Exposure {
    Shares shares{};
    std::size_t steps = 0;
};

std::uint64_t window_minute(std::size_t window) {
    return kStartMinute[window / kMinutesPerPeriod] + window % kMinutesPerPeriod;
}

std::uint64_t step_start(std::size_t step) {
    return window_minute(step / kStepsPerMinute) * kMinuteNs + step % kStepsPerMinute * kStepNs;
}

struct Capture {
    std::vector<Step> steps = std::vector<Step>(kWindows * kStepsPerMinute);
    std::size_t book_events = 0;
    std::uint64_t covered_through_ns = 0;
    z_off_t input_offset = 0;
};

class Input {
public:
    explicit Input(const char* path) : file_(gzopen(path, "rb")) {
        if (file_ != nullptr)
            gzbuffer(file_, 1u << 20);
    }
    ~Input() {
        if (file_ != nullptr)
            gzclose(file_);
    }
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;

    bool next() {
        std::array<unsigned char, 2> length{};
        if (file_ == nullptr || gzread(file_, length.data(), length.size()) != 2)
            return false;
        size = wire::load_be16(length.data());
        return size >= wire::kHeaderSize &&
               gzread(file_, frame.data(), size) == static_cast<int>(size);
    }

    z_off_t offset() const { return gzoffset(file_); }

    std::array<unsigned char, 65535> frame{};
    unsigned int size = 0;

private:
    gzFile file_;
};

bool load_capture(const char* path, std::string_view symbol, Capture& out) {
    const auto fail = [&](const char* description) {
        std::cerr << path << ": " << description << '\n';
        return false;
    };
    Input input(path);
    const auto* frame = input.frame.data();
    if (!input.next() || input.size != kSessionFrame.length['S'] || frame[0] != 'S' ||
        frame[11] != 'O')
        return fail("expected the ITCH Start of Messages frame at the beginning");

    OrderBook<> book({1u << 18, {0, INT32_MAX, 4096}});
    const auto& kernels = active_kernels();
    std::array<char, 8> padded_symbol;
    padded_symbol.fill(' ');
    std::ranges::copy(symbol, padded_symbol.begin());
    std::uint64_t previous_ns = wire::load_be48(frame + 5);
    std::uint16_t locate = 0;
    std::size_t next_step = 0;
    bool market_open = false;
    bool symbol_trading = false;
    bool crossed_open = false;
    const auto eligible = [&] { return market_open && symbol_trading && crossed_open; };

    while (input.next()) {
        const auto type = frame[0];
        const auto frame_locate = wire::load_be16(frame + 1);
        if (type == 'R') {
            if (input.size != kSessionFrame.length['R'])
                return fail("invalid Stock Directory frame length");
            const std::string_view stock(reinterpret_cast<const char*>(frame + 11), 8);
            if (stock == std::string_view(padded_symbol.data(), padded_symbol.size()))
                locate = frame_locate;
        }
        if (type != 'S' && (locate == 0 || frame_locate != locate))
            continue;

        const auto length = kSessionFrame.length[type];
        if (length != 0 && input.size != length)
            return fail("invalid selected-symbol or system frame length");
        const auto ts = wire::load_be48(frame + 5);
        if (ts >= kDayNs)
            return fail("selected symbol or system event is outside one ITCH session day");
        if (ts < previous_ns)
            return fail("selected symbol or system events have decreasing timestamps");
        previous_ns = ts;
        while (next_step < out.steps.size() && step_start(next_step) <= ts) {
            auto& step = out.steps[next_step++];
            step.eligible = eligible();
            if (step.eligible) {
                step.depth = {
                    static_cast<std::uint64_t>(book.qty_at(Side::buy, Price{book.best_bid()})),
                    static_cast<std::uint64_t>(book.qty_at(Side::sell, Price{book.best_ask()}))};
            }
        }
        if (ts >= kEndNs) {
            if (!crossed_open || out.book_events == 0)
                return fail("symbol has no reconstructed opening cross or order lifecycle");
            out.covered_through_ns = ts;
            out.input_offset = input.offset();
            return true;
        }
        Step* step = next_step != 0 && ts < step_start(next_step - 1) + kStepNs
                         ? &out.steps[next_step - 1]
                         : nullptr;

        const bool was_eligible = eligible();
        if (type == 'S') {
            if (frame[11] == 'Q')
                market_open = true;
            else if (frame[11] == 'M' || frame[11] == 'E' || frame[11] == 'C')
                market_open = false;
        } else if (type == 'H') {
            symbol_trading = frame[19] == 'T';
        } else if (type == 'Q' && frame[39] == 'O') {
            crossed_open = true;
        }
        if (step != nullptr && was_eligible != eligible())
            step->eligible = false;
        if (kFrame.length[type] == 0)
            continue;

        const auto best_bid = book.best_bid();
        const auto best_ask = book.best_ask();
        Message message;
        if (!kernels.parse_one(frame, input.size, message))
            return fail("selected-symbol order message could not be decoded");
        const auto tick = book.apply(message);
        if (!ok(tick)) {
            std::cerr << path << ": " << symbol << ' ' << static_cast<char>(type) << " at " << ts
                      << " ns: " << error_text(static_cast<BookError>(tick.error)) << '\n';
            return false;
        }
        ++out.book_events;
        if (step == nullptr || !step->eligible || (type != 'E' && type != 'C'))
            continue;
        const std::size_t side = tick.side == 'B' ? 0 : 1;
        if (tick.price_ticks == (side == 0 ? best_bid : best_ask))
            step->observed[side] += tick.qty;
    }
    std::cerr << path << ": unreadable or truncated before 12:30 ET for " << symbol
              << " (last selected-symbol or system frame at " << previous_ns << " ns ET)\n";
    return false;
}

Windows summarize(const Capture& capture) {
    Windows windows{};
    for (std::size_t index = 0; index < capture.steps.size(); ++index) {
        const auto& step = capture.steps[index];
        if (!step.eligible)
            continue;
        auto& window = windows[index / kStepsPerMinute];
        ++window.eligible_steps;
        for (std::size_t side = 0; side < kSides.size(); ++side)
            window.observed[side] += step.observed[side];
    }
    return windows;
}

Exposure total_exposure(const Windows& windows, std::size_t first, std::size_t last) {
    Exposure total;
    for (std::size_t index = first; index < last; ++index) {
        total.steps += windows[index].eligible_steps;
        for (std::size_t side = 0; side < kSides.size(); ++side)
            total.shares[side] += windows[index].observed[side];
    }
    return total;
}

bool simulate(const Capture& capture, const std::array<double, kSides.size()>& rates,
              Windows& windows) {
    constexpr std::array refs{OrderId{1}, OrderId{2}};
    constexpr std::array prices{Price{100}, Price{101}};
    SimConfig cfg;
    cfg.book = {64, {0, 1024, 4}};
    cfg.event_capacity = 64;
    cfg.bid_depletion_per_us = rates[0];
    cfg.ask_depletion_per_us = rates[1];
    for (cfg.seed = 1; cfg.seed <= kSeeds; ++cfg.seed) {
        ExecutionSimulator sim(cfg);
        for (std::size_t index = 0; index < capture.steps.size(); ++index) {
            const auto& step = capture.steps[index];
            if (!step.eligible)
                continue;
            for (std::size_t side = 0; side < kSides.size(); ++side) {
                const auto depth = step.depth[side];
                if (depth > std::numeric_limits<std::uint32_t>::max())
                    return false;
                if (depth > 0 &&
                    !ok(sim.seed_external(refs[side], kSides[side],
                                          Qty{static_cast<std::int64_t>(depth)}, prices[side])))
                    return false;
            }
            sim.advance_time(kStepNs);
            auto& totals = windows[index / kStepsPerMinute].simulated_sum;
            for (const auto& trade : sim.trades())
                totals[trade.aggressor_buy] += trade.qty;
            // Clear unused depth after accounting for the simulated executions.
            for (std::size_t side = 0; side < kSides.size(); ++side) {
                const auto remainder = sim.book().remaining_of(refs[side]);
                if (remainder > 0)
                    sim.apply_external(kSides[side], prices[side], remainder);
            }
            sim.clear_events();
        }
    }
    return true;
}

struct ErrorStats {
    std::size_t windows = 0;
    double observed = 0;
    double simulated = 0;
    double abs_error = 0;
    double observed_sq = 0;
    double simulated_sq = 0;

    void add(const Window& window, std::size_t side) {
        if (window.eligible_steps == 0)
            return;
        ++windows;
        const auto actual = static_cast<double>(window.observed[side]);
        const auto model = static_cast<double>(window.simulated_sum[side]) / kSeeds;
        observed += actual;
        simulated += model;
        abs_error += std::abs(model - actual);
        observed_sq += actual * actual;
        simulated_sq += model * model;
    }
};

void report(const char* symbol, const char* train_path, const char* test_path, const Capture& train,
            const Capture& test, const Windows& fit, const Windows& evaluate,
            const std::array<double, kSides.size()>& rates) {
    std::cout << "# Nasdaq touch depletion calibration for " << symbol << "\n\n"
              << "Fit input `" << std::filesystem::path(train_path).filename().string() << "`, "
              << train.book_events << " order messages, coverage through "
              << train.covered_through_ns << " ns ET, input byte offset " << train.input_offset
              << ".\n\nHeld-out input `" << std::filesystem::path(test_path).filename().string()
              << "`, " << test.book_events << " order messages, coverage through "
              << test.covered_through_ns << " ns ET, input byte offset " << test.input_offset
              << ".\n\n"
              << "| Fit shares | Bid | Ask | Eligible seconds |\n|---|---:|---:|---:|\n";
    for (std::size_t period = 0; period < kStartMinute.size(); ++period) {
        const auto start = period * kMinutesPerPeriod;
        const auto total = total_exposure(fit, start, start + kMinutesPerPeriod);
        std::cout << "| " << kPeriodName[period] << " | " << total.shares[0] << " | "
                  << total.shares[1] << " | " << static_cast<double>(total.steps) * kStepNs / 1e9
                  << " |\n";
    }
    std::cout << std::fixed << std::setprecision(10) << "\nFitted `--depletion " << rates[0] << ','
              << rates[1] << "` in shares per microsecond.\n\n"
              << "| Period | Side | Minutes | Observed shares | Simulated shares | Bias per minute "
                 "| MAE per minute | WAPE | Observed SD | Simulated SD |\n"
              << "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|\n"
              << std::setprecision(1);
    for (std::size_t period = 0; period < kStartMinute.size(); ++period) {
        for (std::size_t side = 0; side < kSides.size(); ++side) {
            ErrorStats stats;
            for (std::size_t index = period * kMinutesPerPeriod;
                 index < (period + 1) * kMinutesPerPeriod; ++index)
                stats.add(evaluate[index], side);
            const auto n = static_cast<double>(stats.windows);
            std::cout << "| " << kPeriodName[period] << " | " << kSideName[side] << " | "
                      << stats.windows << " | " << static_cast<std::uint64_t>(stats.observed)
                      << " | " << stats.simulated << " | " << (stats.simulated - stats.observed) / n
                      << " | " << stats.abs_error / n << " | ";
            if (stats.observed > 0)
                std::cout << stats.abs_error / stats.observed * 100 << "%";
            else
                std::cout << "n/a";
            const auto sd = [n](double sum, double squares) {
                const double mean = sum / n;
                return std::sqrt(std::max(0.0, squares / n - mean * mean));
            };
            std::cout << " | " << sd(stats.observed, stats.observed_sq) << " | "
                      << sd(stats.simulated, stats.simulated_sq) << " |\n";
        }
    }
    std::cout << "\n| Start ET | Eligible seconds | Observed bid | Simulated bid | Observed ask | "
                 "Simulated ask |\n|---|---:|---:|---:|---:|---:|\n";
    for (std::size_t index = 0; index < evaluate.size(); ++index) {
        const auto minute = window_minute(index);
        const auto& window = evaluate[index];
        std::cout << "| " << std::setfill('0') << std::setw(2) << minute / 60 << ':' << std::setw(2)
                  << minute % 60 << std::setfill(' ') << " | "
                  << static_cast<double>(window.eligible_steps) * kStepNs / 1e9 << " | "
                  << window.observed[0] << " | "
                  << static_cast<double>(window.simulated_sum[0]) / kSeeds << " | "
                  << window.observed[1] << " | "
                  << static_cast<double>(window.simulated_sum[1]) / kSeeds << " |\n";
    }
}

bool has_period_coverage(const Windows& windows) {
    for (std::size_t first = 0; first < kWindows; first += kMinutesPerPeriod) {
        if (total_exposure(windows, first, first + kMinutesPerPeriod).steps == 0)
            return false;
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 4 || std::string_view(argv[1]).empty() || std::string_view(argv[1]).size() > 8) {
        std::cerr << "usage: mog-calibrate-depletion SYMBOL FIT.itch[.gz] HELDOUT.itch[.gz]\n";
        return 2;
    }
    std::error_code error;
    if (std::filesystem::equivalent(argv[2], argv[3], error)) {
        std::cerr << "fit and held-out captures must be different files from distinct sessions\n";
        return 2;
    }
    Capture train;
    Capture test;
    if (!load_capture(argv[2], argv[1], train) || !load_capture(argv[3], argv[1], test))
        return 1;
    const auto fit = summarize(train);
    auto evaluate = summarize(test);
    if (!has_period_coverage(fit) || !has_period_coverage(evaluate)) {
        std::cerr << "both sessions must have eligible trading time at the open and midday\n";
        return 1;
    }
    const auto exposure = total_exposure(fit, 0, fit.size());
    const auto duration_us = static_cast<double>(exposure.steps) * kStepNs / 1e3;
    const std::array rates{static_cast<double>(exposure.shares[0]) / duration_us,
                           static_cast<double>(exposure.shares[1]) / duration_us};
    if (!simulate(test, rates, evaluate)) {
        std::cerr << "could not seed observed touch depth in native simulator\n";
        return 1;
    }
    report(argv[1], argv[2], argv[3], train, test, fit, evaluate, rates);
    return 0;
}
