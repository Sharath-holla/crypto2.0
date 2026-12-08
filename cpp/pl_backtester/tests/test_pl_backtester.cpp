// Self-contained tests (no framework). Run via ctest or ./test_pl_backtester.
#include "pl_backtester.hpp"

#include <cmath>
#include <iostream>

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::cerr << "FAIL " << __LINE__ << ": " #cond "\n";                 \
            ++failures;                                                          \
        }                                                                        \
    } while (0)
#define CHECK_NEAR(a, b) CHECK(std::fabs((a) - (b)) < 1e-9)

using namespace plbt;

constexpr int64_t T0 = 1767225600000000LL;  // 2026-01-01T00:00:00Z
constexpr int64_t M = kUsPerMinute;

static std::vector<Candle> bars(std::vector<double> opens, int minutes = 5) {
    std::vector<Candle> v;
    for (size_t i = 0; i < opens.size(); ++i) v.push_back({T0 + int64_t(i) * minutes * M, opens[i]});
    return v;
}

static Config base() {
    Config c;
    c.horizon_minutes = 10;
    c.latency_ms = 0;
    c.random_runs = 0;
    return c;
}

int main() {
    // 1. Long trade: entry at bar 0 open (100), exit 10 min later at bar 2 open (110).
    {
        CandleMap cm{{"BTCUSDT", bars({100, 105, 110, 90})}};
        std::vector<Signal> s{{"BTCUSDT", T0, Side::Long}};
        auto c = base();
        auto r = run(cm, s, {}, c);
        CHECK(r.trades.size() == 1);
        const auto& t = r.trades[0];
        CHECK_NEAR(t.gross_return, 0.10);
        CHECK_NEAR(t.cost_return, 11.0 / 10000);  // 4+4 fee, 1 spread, 1+1 slippage
        CHECK_NEAR(t.net_pnl_usdt, (0.10 - 0.0011) * 1000);
        CHECK_NEAR(t.tax_usdt, t.net_pnl_usdt * 0.30);
        CHECK_NEAR(t.tds_usdt, 1100 * 0.01);  // sell leg of a long = exit value
    }
    // 2. Short winning trade; TDS is on the entry (sell) leg.
    {
        CandleMap cm{{"ETHUSDT", bars({100, 100, 90})}};
        auto r = run(cm, {{"ETHUSDT", T0, Side::Short}}, {}, base());
        CHECK(r.trades.size() == 1);
        CHECK_NEAR(r.trades[0].gross_return, 0.10);
        CHECK_NEAR(r.trades[0].tds_usdt, 10.0);
    }
    // 3. Losses are taxed at 0 and do not offset gains (no set-off).
    {
        CandleMap cm{{"A", bars({100, 100, 110, 110, 99})}};
        // trade 1: long 100->110 win, trade 2: long 110->99 loss
        std::vector<Signal> s{{"A", T0, Side::Long}, {"A", T0 + 10 * M, Side::Long}};
        auto r = run(cm, s, {}, base());
        CHECK(r.trades.size() == 2);
        CHECK(r.trades[1].tax_usdt == 0.0);
        CHECK_NEAR(r.stats.tax, r.trades[0].net_pnl_usdt * 0.30);
        CHECK(r.stats.net_pnl_post_tax < r.stats.net_pnl_pre_tax);
    }
    // 4. Latency pushes entry to the next bar.
    {
        CandleMap cm{{"A", bars({100, 120, 130, 140})}};
        auto c = base();
        c.latency_ms = 1000;
        auto r = run(cm, {{"A", T0, Side::Long}}, {}, c);
        CHECK(r.trades.size() == 1);
        CHECK(r.trades[0].entry_time_us == T0 + 5 * M);
        CHECK_NEAR(r.trades[0].entry_price, 120.0);
    }
    // 5. Missing exit candle is skipped, never filled.
    {
        std::vector<Candle> v{{T0, 100}, {T0 + 5 * M, 101}};  // no bar at +10m
        CandleMap cm{{"A", v}};
        auto r = run(cm, {{"A", T0, Side::Long}}, {}, base());
        CHECK(r.trades.empty());
        CHECK(r.skips.missing_exit_bar == 1);
    }
    // 6. Overlapping signal on same symbol is skipped; NO_TRADE counted.
    {
        CandleMap cm{{"A", bars({100, 101, 102, 103, 104})}};
        std::vector<Signal> s{{"A", T0, Side::Long}, {"A", T0 + 5 * M, Side::Short},
                              {"A", T0 + 5 * M, Side::Flat}};
        auto r = run(cm, s, {}, base());
        CHECK(r.trades.size() == 1);
        CHECK(r.skips.overlapping_position == 1);
        CHECK(r.skips.flat_signal == 1);
    }
    // 7. Funding: long pays a positive rate inside (entry, exit].
    {
        CandleMap cm{{"A", bars({100, 100, 100})}};
        FundingMap fm{{"A", {{T0 + 5 * M, 0.0001}, {T0, 0.5}}}};
        std::sort(fm["A"].begin(), fm["A"].end(), [](auto& a, auto& b) { return a.time_us < b.time_us; });
        auto r = run(cm, {{"A", T0, Side::Long}}, fm, base());
        CHECK_NEAR(r.trades[0].funding_return, -0.0001);  // event at entry time excluded
    }
    // 8. Cutoff guard: data at/after 2026-07-01 is refused; cutoff cannot be raised.
    {
        Config c = base();
        bool threw = false;
        try { enforce_cutoff(kResearchCutoffUs, c, "x"); } catch (...) { threw = true; }
        CHECK(threw);
        c.cutoff_us = kResearchCutoffUs + 1;
        threw = false;
        try { run({}, {}, {}, c); } catch (...) { threw = true; }
        CHECK(threw);
    }
    // 9. Random baseline is deterministic for a seed and sane.
    {
        std::vector<double> opens;
        for (int i = 0; i < 400; ++i) opens.push_back(100 + std::sin(i * 0.7) * 3);
        CandleMap cm{{"A", bars(opens)}};
        std::vector<Signal> s;
        for (int i = 0; i < 390; i += 2) s.push_back({"A", T0 + i * 5 * M, Side::Long});
        auto c = base();
        c.random_runs = 200;
        auto r1 = run(cm, s, {}, c);
        auto r2 = run(cm, s, {}, c);
        CHECK(r1.baseline.runs == 200);
        CHECK_NEAR(r1.baseline.mean_post_tax, r2.baseline.mean_post_tax);
        CHECK(r1.baseline.p05 <= r1.baseline.p50 && r1.baseline.p50 <= r1.baseline.p95);
        CHECK(r1.baseline.fraction_beating_strategy >= 0 && r1.baseline.fraction_beating_strategy <= 1);
        // random direction pays costs on every trade, so its median is negative on flat-ish data
        CHECK(r1.baseline.p50 < 0);
    }
    // 10. Drawdown and t-stat basics.
    {
        CandleMap cm{{"A", bars({100, 100, 110, 110, 99, 99, 108.9})}};
        std::vector<Signal> s{{"A", T0, Side::Long}, {"A", T0 + 10 * M, Side::Long},
                              {"A", T0 + 20 * M, Side::Long}};
        auto r = run(cm, s, {}, base());
        CHECK(r.trades.size() == 3);
        CHECK(r.stats.max_drawdown_usdt > 0);
        CHECK(r.stats.wins == 2);
        CHECK(std::isfinite(r.stats.t_stat));
    }

    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "all pl_backtester tests passed\n";
    return 0;
}
