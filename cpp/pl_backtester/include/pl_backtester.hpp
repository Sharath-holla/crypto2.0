// Crypto 2.0 / 3.0 — C++ P&L backtester (research only).
//
// Replays model decisions (LONG / SHORT / NO_TRADE) against historical candle
// opens and reports P&L after fees, spread, slippage, entry latency, optional
// funding, and the Indian VDA tax model (30% on gains, no loss set-off, 1% TDS).
// A random-direction baseline with identical timing and costs is run alongside.
//
// This is NOT an execution engine. It has no exchange, account, or order access.
// Timing follows docs/BACKTESTING.md: feature_time is the close of the signal
// bar; the entry is the first candle open at or after feature_time + latency.
// Missing candles are reported and skipped, never filled.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace plbt {

// 2026-07-01T00:00:00Z. The Phase 6/7 research cutoff. July is an unused buffer
// and August is the LOCKED_UNUSED prospective holdout; nothing at or after this
// instant may be loaded. The cutoff can be lowered but never raised.
constexpr int64_t kResearchCutoffUs = 1782864000000000LL;
constexpr int64_t kUsPerMinute = 60'000'000LL;
constexpr int64_t kUsPerMs = 1'000LL;

enum class Side { Long = 1, Short = -1, Flat = 0 };

struct Candle {
    int64_t open_time_us;
    double open;
};

struct Signal {
    std::string symbol;
    int64_t feature_time_us;
    Side side;
};

struct FundingEvent {
    int64_t time_us;
    double rate;  // positive: longs pay shorts
};

struct Config {
    int bar_minutes = 5;
    int horizon_minutes = 60;
    int64_t latency_ms = 1000;            // decision -> order delay
    double notional_usdt = 1000.0;        // fixed per trade, no leverage
    double taker_fee_bps_per_side = 4.0;  // matches configs/phase7 high_liquidity tier
    double spread_bps_round_trip = 1.0;
    double slippage_bps_per_side = 1.0;
    double cost_multiplier = 1.0;         // stress test: 1.0, 1.5, 2.0, 3.0
    double tax_rate = 0.30;               // India s.115BBH VDA rate on gains
    double cess_rate = 0.0;               // set 0.04 to add health & education cess on tax
    double tds_rate = 0.01;               // India s.194S TDS on sell-side consideration
    int random_runs = 1000;
    uint64_t seed = 42;
    int64_t cutoff_us = kResearchCutoffUs;
};

struct Trade {
    std::string symbol;
    int64_t feature_time_us;
    int64_t entry_time_us;
    int64_t exit_time_us;
    int direction;
    double entry_price;
    double exit_price;
    double gross_return;
    double cost_return;
    double funding_return;
    double net_return;
    double net_pnl_usdt;
    double tax_usdt;   // 0 for losing trades: VDA losses cannot be set off
    double tds_usdt;   // withheld on the sell leg; creditable against tax
};

struct Skips {
    long flat_signal = 0;
    long missing_entry_bar = 0;
    long missing_exit_bar = 0;
    long overlapping_position = 0;
    long unknown_symbol = 0;
};

struct Stats {
    long trades = 0;
    long wins = 0;
    double gross_pnl = 0, cost_pnl = 0, funding_pnl = 0, net_pnl_pre_tax = 0;
    double tax = 0, net_pnl_post_tax = 0, tds_withheld = 0;
    double avg_win = 0, avg_loss = 0, profit_factor = 0, win_rate = 0;
    double max_drawdown_usdt = 0;
    double mean_trade_return = 0, std_trade_return = 0, t_stat = 0;
};

struct Baseline {
    int runs = 0;
    double mean_post_tax = 0, p05 = 0, p50 = 0, p95 = 0;
    double fraction_beating_strategy = 0;  // empirical one-sided p-value
};

struct Result {
    std::vector<Trade> trades;
    Skips skips;
    Stats stats;
    Baseline baseline;
};

// ---------------------------------------------------------------- CSV helpers

inline std::vector<std::string> split_csv_line(const std::string& line) {
    std::vector<std::string> out;
    std::string cell;
    std::stringstream ss(line);
    while (std::getline(ss, cell, ',')) {
        while (!cell.empty() && (cell.back() == '\r' || cell.back() == ' ')) cell.pop_back();
        size_t i = 0;
        while (i < cell.size() && cell[i] == ' ') ++i;
        out.push_back(cell.substr(i));
    }
    return out;
}

inline std::map<std::string, size_t> header_index(const std::string& line,
                                                  const std::vector<std::string>& required,
                                                  const std::string& file) {
    std::map<std::string, size_t> idx;
    auto cols = split_csv_line(line);
    for (size_t i = 0; i < cols.size(); ++i) idx[cols[i]] = i;
    for (const auto& r : required)
        if (!idx.count(r)) throw std::runtime_error(file + ": missing column '" + r + "'");
    return idx;
}

inline int64_t parse_i64(const std::string& s, const std::string& ctx) {
    try {
        size_t pos = 0;
        long long v = std::stoll(s, &pos);
        if (pos != s.size()) throw std::invalid_argument("trailing");
        return v;
    } catch (...) {
        throw std::runtime_error(ctx + ": bad integer '" + s + "'");
    }
}

inline double parse_f64(const std::string& s, const std::string& ctx) {
    try {
        size_t pos = 0;
        double v = std::stod(s, &pos);
        if (pos != s.size() || !std::isfinite(v)) throw std::invalid_argument("bad");
        return v;
    } catch (...) {
        throw std::runtime_error(ctx + ": bad number '" + s + "'");
    }
}

inline void enforce_cutoff(int64_t t, const Config& c, const std::string& ctx) {
    if (t >= c.cutoff_us)
        throw std::runtime_error(ctx + ": timestamp " + std::to_string(t) +
                                 " is at/after the research cutoff; July and the August "
                                 "holdout must stay unused. Remove those rows.");
}

inline Side parse_side(const std::string& s, const std::string& ctx) {
    if (s == "LONG") return Side::Long;
    if (s == "SHORT") return Side::Short;
    if (s == "NO_TRADE") return Side::Flat;
    throw std::runtime_error(ctx + ": decision must be LONG, SHORT or NO_TRADE, got '" + s + "'");
}

using CandleMap = std::unordered_map<std::string, std::vector<Candle>>;
using FundingMap = std::unordered_map<std::string, std::vector<FundingEvent>>;

// candles CSV: symbol,open_time_us,open   (extra columns ignored)
inline CandleMap load_candles(const std::string& path, const Config& c) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path);
    std::string line;
    std::getline(in, line);
    auto h = header_index(line, {"symbol", "open_time_us", "open"}, path);
    CandleMap m;
    long n = 1;
    while (std::getline(in, line)) {
        ++n;
        if (line.empty()) continue;
        auto f = split_csv_line(line);
        std::string ctx = path + ":" + std::to_string(n);
        int64_t t = parse_i64(f.at(h["open_time_us"]), ctx);
        enforce_cutoff(t, c, ctx);
        double o = parse_f64(f.at(h["open"]), ctx);
        if (o <= 0) throw std::runtime_error(ctx + ": non-positive open");
        m[f.at(h["symbol"])].push_back({t, o});
    }
    for (auto& [sym, v] : m) {
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.open_time_us < b.open_time_us; });
        for (size_t i = 1; i < v.size(); ++i)
            if (v[i].open_time_us == v[i - 1].open_time_us)
                throw std::runtime_error(path + ": duplicate candle for " + sym);
    }
    return m;
}

// signals CSV: symbol,feature_time_us,decision
inline std::vector<Signal> load_signals(const std::string& path, const Config& c) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path);
    std::string line;
    std::getline(in, line);
    auto h = header_index(line, {"symbol", "feature_time_us", "decision"}, path);
    std::vector<Signal> out;
    long n = 1;
    while (std::getline(in, line)) {
        ++n;
        if (line.empty()) continue;
        auto f = split_csv_line(line);
        std::string ctx = path + ":" + std::to_string(n);
        int64_t t = parse_i64(f.at(h["feature_time_us"]), ctx);
        enforce_cutoff(t, c, ctx);
        out.push_back({f.at(h["symbol"]), t, parse_side(f.at(h["decision"]), ctx)});
    }
    std::stable_sort(out.begin(), out.end(),
                     [](auto& a, auto& b) { return a.feature_time_us < b.feature_time_us; });
    return out;
}

// funding CSV (optional): symbol,funding_time_us,funding_rate
inline FundingMap load_funding(const std::string& path, const Config& c) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path);
    std::string line;
    std::getline(in, line);
    auto h = header_index(line, {"symbol", "funding_time_us", "funding_rate"}, path);
    FundingMap m;
    long n = 1;
    while (std::getline(in, line)) {
        ++n;
        if (line.empty()) continue;
        auto f = split_csv_line(line);
        std::string ctx = path + ":" + std::to_string(n);
        int64_t t = parse_i64(f.at(h["funding_time_us"]), ctx);
        enforce_cutoff(t, c, ctx);
        m[f.at(h["symbol"])].push_back({t, parse_f64(f.at(h["funding_rate"]), ctx)});
    }
    for (auto& [_, v] : m)
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.time_us < b.time_us; });
    return m;
}

// ------------------------------------------------------------------ engine

// First candle with open_time in [target, target + bar). Missing -> -1.
inline long find_bar(const std::vector<Candle>& v, int64_t target, int64_t bar_us) {
    auto it = std::lower_bound(v.begin(), v.end(), target,
                               [](const Candle& c, int64_t t) { return c.open_time_us < t; });
    if (it == v.end() || it->open_time_us >= target + bar_us) return -1;
    return static_cast<long>(it - v.begin());
}

inline double round_trip_cost_return(const Config& c) {
    double bps = 2 * c.taker_fee_bps_per_side + c.spread_bps_round_trip + 2 * c.slippage_bps_per_side;
    return bps * c.cost_multiplier / 10'000.0;
}

// Funding paid by a position over (entry, exit]. Long pays positive rates.
inline double funding_return(const FundingMap& fm, const std::string& sym, int64_t entry,
                             int64_t exit, int direction, double entry_px, double exit_px) {
    auto it = fm.find(sym);
    if (it == fm.end()) return 0.0;
    double total = 0.0;
    for (const auto& e : it->second) {
        if (e.time_us <= entry) continue;
        if (e.time_us > exit) break;
        // approximate mark at funding time by linear interpolation between entry and exit
        double w = double(e.time_us - entry) / double(exit - entry);
        double mark_ratio = (entry_px + w * (exit_px - entry_px)) / entry_px;
        total += -direction * e.rate * mark_ratio;
    }
    return total;
}

// Tax and TDS for one trade under the configured Indian VDA model.
inline void apply_tax(Trade& t, const Config& c) {
    double gain = t.net_pnl_usdt;
    t.tax_usdt = gain > 0 ? gain * c.tax_rate * (1.0 + c.cess_rate) : 0.0;
    // Sell leg: exit for a long, entry for a short. Consideration in USDT.
    double sell_notional = t.direction > 0 ? c.notional_usdt * (t.exit_price / t.entry_price)
                                           : c.notional_usdt;
    t.tds_usdt = sell_notional * c.tds_rate;
}

inline Stats compute_stats(const std::vector<Trade>& trades) {
    Stats s;
    s.trades = static_cast<long>(trades.size());
    double win_sum = 0, loss_sum = 0, peak = 0, equity = 0, sum_r = 0, sum_r2 = 0;
    for (const auto& t : trades) {
        s.net_pnl_pre_tax += t.net_pnl_usdt;
        s.tax += t.tax_usdt;
        s.tds_withheld += t.tds_usdt;
        if (t.net_pnl_usdt > 0) { ++s.wins; win_sum += t.net_pnl_usdt; }
        else loss_sum += t.net_pnl_usdt;
        equity += t.net_pnl_usdt - t.tax_usdt;
        peak = std::max(peak, equity);
        s.max_drawdown_usdt = std::max(s.max_drawdown_usdt, peak - equity);
        sum_r += t.net_return;
        sum_r2 += t.net_return * t.net_return;
    }
    s.net_pnl_post_tax = s.net_pnl_pre_tax - s.tax;
    if (s.trades > 0) {
        s.win_rate = double(s.wins) / s.trades;
        s.mean_trade_return = sum_r / s.trades;
        if (s.wins) s.avg_win = win_sum / s.wins;
        if (s.trades - s.wins) s.avg_loss = loss_sum / (s.trades - s.wins);
        s.profit_factor = loss_sum < 0 ? win_sum / -loss_sum : 0.0;
        if (s.trades > 1) {
            double var = (sum_r2 - s.trades * s.mean_trade_return * s.mean_trade_return) / (s.trades - 1);
            s.std_trade_return = var > 0 ? std::sqrt(var) : 0.0;
            if (s.std_trade_return > 0)
                s.t_stat = s.mean_trade_return / s.std_trade_return * std::sqrt(double(s.trades));
        }
    }
    return s;
}

inline Result run(const CandleMap& candles, const std::vector<Signal>& signals,
                  const FundingMap& funding, const Config& c) {
    if (c.cutoff_us > kResearchCutoffUs)
        throw std::runtime_error("cutoff cannot be later than 2026-07-01T00:00:00Z");
    if (c.bar_minutes <= 0 || c.horizon_minutes <= 0 || c.latency_ms < 0 || c.notional_usdt <= 0)
        throw std::runtime_error("invalid config");

    Result r;
    const int64_t bar_us = c.bar_minutes * kUsPerMinute;
    const int64_t horizon_us = c.horizon_minutes * kUsPerMinute;
    const double cost = round_trip_cost_return(c);
    std::unordered_map<std::string, int64_t> busy_until;

    for (const auto& s : signals) {
        if (s.side == Side::Flat) { ++r.skips.flat_signal; continue; }
        auto cit = candles.find(s.symbol);
        if (cit == candles.end()) { ++r.skips.unknown_symbol; continue; }
        const auto& v = cit->second;

        int64_t required_entry = s.feature_time_us + c.latency_ms * kUsPerMs;
        long ei = find_bar(v, required_entry, bar_us);
        if (ei < 0) { ++r.skips.missing_entry_bar; continue; }
        int64_t entry_t = v[ei].open_time_us;
        if (entry_t < busy_until[s.symbol]) { ++r.skips.overlapping_position; continue; }

        long xi = find_bar(v, entry_t + horizon_us, bar_us);
        if (xi < 0) { ++r.skips.missing_exit_bar; continue; }
        int64_t exit_t = v[xi].open_time_us;
        if (exit_t >= c.cutoff_us) { ++r.skips.missing_exit_bar; continue; }

        Trade t;
        t.symbol = s.symbol;
        t.feature_time_us = s.feature_time_us;
        t.entry_time_us = entry_t;
        t.exit_time_us = exit_t;
        t.direction = static_cast<int>(s.side);
        t.entry_price = v[ei].open;
        t.exit_price = v[xi].open;
        t.gross_return = t.direction * (t.exit_price / t.entry_price - 1.0);
        t.cost_return = cost;
        t.funding_return = funding_return(funding, s.symbol, entry_t, exit_t, t.direction,
                                          t.entry_price, t.exit_price);
        t.net_return = t.gross_return - t.cost_return + t.funding_return;
        t.net_pnl_usdt = t.net_return * c.notional_usdt;
        apply_tax(t, c);
        busy_until[s.symbol] = exit_t;
        r.trades.push_back(t);
    }

    r.stats = compute_stats(r.trades);
    for (const auto& t : r.trades) {
        r.stats.gross_pnl += t.gross_return * c.notional_usdt;
        r.stats.cost_pnl -= t.cost_return * c.notional_usdt;
        r.stats.funding_pnl += t.funding_return * c.notional_usdt;
    }

    // Random-direction baseline: same trades, same timing and costs, coin-flip side.
    if (c.random_runs > 0 && !r.trades.empty()) {
        std::mt19937_64 rng(c.seed);
        std::bernoulli_distribution coin(0.5);
        std::vector<double> outcomes;
        outcomes.reserve(c.random_runs);
        for (int run = 0; run < c.random_runs; ++run) {
            double post_tax = 0;
            for (const auto& base : r.trades) {
                Trade t = base;
                t.direction = coin(rng) ? 1 : -1;
                double raw = t.exit_price / t.entry_price - 1.0;
                double fund_long = funding_return(funding, t.symbol, t.entry_time_us, t.exit_time_us,
                                                  1, t.entry_price, t.exit_price);
                t.gross_return = t.direction * raw;
                t.funding_return = t.direction * fund_long;
                t.net_return = t.gross_return - t.cost_return + t.funding_return;
                t.net_pnl_usdt = t.net_return * c.notional_usdt;
                apply_tax(t, c);
                post_tax += t.net_pnl_usdt - t.tax_usdt;
            }
            outcomes.push_back(post_tax);
        }
        std::sort(outcomes.begin(), outcomes.end());
        auto pct = [&](double p) {
            size_t i = static_cast<size_t>(std::floor(p * (outcomes.size() - 1)));
            return outcomes[i];
        };
        double sum = 0;
        long beating = 0;
        for (double o : outcomes) {
            sum += o;
            if (o >= r.stats.net_pnl_post_tax) ++beating;
        }
        r.baseline.runs = c.random_runs;
        r.baseline.mean_post_tax = sum / outcomes.size();
        r.baseline.p05 = pct(0.05);
        r.baseline.p50 = pct(0.50);
        r.baseline.p95 = pct(0.95);
        r.baseline.fraction_beating_strategy = double(beating) / outcomes.size();
    }
    return r;
}

}  // namespace plbt
