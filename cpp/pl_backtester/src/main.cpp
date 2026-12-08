// pl_backtest — command-line front end for the C++ P&L backtester.
#include "pl_backtester.hpp"

#include <cstdio>
#include <iomanip>
#include <iostream>

namespace {

void usage() {
    std::cerr <<
        "Usage: pl_backtest --candles FILE --signals FILE [options]\n"
        "  --funding FILE          optional symbol,funding_time_us,funding_rate\n"
        "  --out-dir DIR           where summary.json and trades.csv go (default .)\n"
        "  --bar-minutes N         candle interval (default 5)\n"
        "  --horizon-minutes N     holding period (default 60)\n"
        "  --latency-ms N          decision-to-order delay (default 1000)\n"
        "  --notional N            USDT per trade, no leverage (default 1000)\n"
        "  --fee-bps N             taker fee per side (default 4)\n"
        "  --spread-bps N          round-trip spread (default 1)\n"
        "  --slippage-bps N        slippage per side (default 1)\n"
        "  --cost-multiplier N     stress multiplier on fee+spread+slippage (default 1)\n"
        "  --tax-rate N            tax on profitable trades (default 0.30)\n"
        "  --cess-rate N           cess on tax, e.g. 0.04 (default 0)\n"
        "  --tds-rate N            TDS on sell leg (default 0.01)\n"
        "  --random-runs N         random-direction baseline runs (default 1000)\n"
        "  --seed N                RNG seed (default 42)\n"
        "  --cutoff-us N           lower the data cutoff (cannot exceed 2026-07-01)\n";
}

void write_trades(const std::string& path, const std::vector<plbt::Trade>& trades) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("cannot write " + path);
    out << "symbol,feature_time_us,entry_time_us,exit_time_us,direction,entry_price,exit_price,"
           "gross_return,cost_return,funding_return,net_return,net_pnl_usdt,tax_usdt,tds_usdt\n";
    out << std::setprecision(12);
    for (const auto& t : trades)
        out << t.symbol << ',' << t.feature_time_us << ',' << t.entry_time_us << ','
            << t.exit_time_us << ',' << (t.direction > 0 ? "LONG" : "SHORT") << ','
            << t.entry_price << ',' << t.exit_price << ',' << t.gross_return << ','
            << t.cost_return << ',' << t.funding_return << ',' << t.net_return << ','
            << t.net_pnl_usdt << ',' << t.tax_usdt << ',' << t.tds_usdt << '\n';
}

void write_summary(std::ostream& o, const plbt::Result& r, const plbt::Config& c) {
    const auto& s = r.stats;
    const auto& b = r.baseline;
    o << std::setprecision(10) << "{\n"
      << "  \"classification\": \"RESEARCH BACKTEST - NOT A PROFITABILITY CLAIM\",\n"
      << "  \"config\": {\"bar_minutes\": " << c.bar_minutes
      << ", \"horizon_minutes\": " << c.horizon_minutes << ", \"latency_ms\": " << c.latency_ms
      << ", \"notional_usdt\": " << c.notional_usdt
      << ", \"taker_fee_bps_per_side\": " << c.taker_fee_bps_per_side
      << ", \"spread_bps_round_trip\": " << c.spread_bps_round_trip
      << ", \"slippage_bps_per_side\": " << c.slippage_bps_per_side
      << ", \"cost_multiplier\": " << c.cost_multiplier << ", \"tax_rate\": " << c.tax_rate
      << ", \"cess_rate\": " << c.cess_rate << ", \"tds_rate\": " << c.tds_rate
      << ", \"cutoff_us\": " << c.cutoff_us << "},\n"
      << "  \"trades\": " << s.trades << ",\n"
      << "  \"win_rate\": " << s.win_rate << ",\n"
      << "  \"gross_pnl_usdt\": " << s.gross_pnl << ",\n"
      << "  \"cost_pnl_usdt\": " << s.cost_pnl << ",\n"
      << "  \"funding_pnl_usdt\": " << s.funding_pnl << ",\n"
      << "  \"net_pnl_pre_tax_usdt\": " << s.net_pnl_pre_tax << ",\n"
      << "  \"tax_usdt\": " << s.tax << ",\n"
      << "  \"net_pnl_post_tax_usdt\": " << s.net_pnl_post_tax << ",\n"
      << "  \"tds_withheld_usdt\": " << s.tds_withheld << ",\n"
      << "  \"tax_due_after_tds_credit_usdt\": " << (s.tax - s.tds_withheld) << ",\n"
      << "  \"avg_win_usdt\": " << s.avg_win << ",\n"
      << "  \"avg_loss_usdt\": " << s.avg_loss << ",\n"
      << "  \"profit_factor\": " << s.profit_factor << ",\n"
      << "  \"max_drawdown_post_tax_usdt\": " << s.max_drawdown_usdt << ",\n"
      << "  \"mean_trade_return\": " << s.mean_trade_return << ",\n"
      << "  \"std_trade_return\": " << s.std_trade_return << ",\n"
      << "  \"t_stat\": " << s.t_stat << ",\n"
      << "  \"random_baseline\": {\"runs\": " << b.runs << ", \"mean_post_tax_usdt\": "
      << b.mean_post_tax << ", \"p05\": " << b.p05 << ", \"p50\": " << b.p50
      << ", \"p95\": " << b.p95 << ", \"fraction_beating_strategy\": "
      << b.fraction_beating_strategy << "},\n"
      << "  \"skipped\": {\"no_trade\": " << r.skips.flat_signal
      << ", \"missing_entry_bar\": " << r.skips.missing_entry_bar
      << ", \"missing_exit_bar\": " << r.skips.missing_exit_bar
      << ", \"overlapping_position\": " << r.skips.overlapping_position
      << ", \"unknown_symbol\": " << r.skips.unknown_symbol << "}\n"
      << "}\n";
}

}  // namespace

int main(int argc, char** argv) {
    plbt::Config c;
    std::string candles, signals, funding, out_dir = ".";
    try {
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            auto next = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error("missing value for " + a);
                return argv[++i];
            };
            if (a == "--candles") candles = next();
            else if (a == "--signals") signals = next();
            else if (a == "--funding") funding = next();
            else if (a == "--out-dir") out_dir = next();
            else if (a == "--bar-minutes") c.bar_minutes = std::stoi(next());
            else if (a == "--horizon-minutes") c.horizon_minutes = std::stoi(next());
            else if (a == "--latency-ms") c.latency_ms = std::stoll(next());
            else if (a == "--notional") c.notional_usdt = std::stod(next());
            else if (a == "--fee-bps") c.taker_fee_bps_per_side = std::stod(next());
            else if (a == "--spread-bps") c.spread_bps_round_trip = std::stod(next());
            else if (a == "--slippage-bps") c.slippage_bps_per_side = std::stod(next());
            else if (a == "--cost-multiplier") c.cost_multiplier = std::stod(next());
            else if (a == "--tax-rate") c.tax_rate = std::stod(next());
            else if (a == "--cess-rate") c.cess_rate = std::stod(next());
            else if (a == "--tds-rate") c.tds_rate = std::stod(next());
            else if (a == "--random-runs") c.random_runs = std::stoi(next());
            else if (a == "--seed") c.seed = std::stoull(next());
            else if (a == "--cutoff-us") c.cutoff_us = std::stoll(next());
            else if (a == "-h" || a == "--help") { usage(); return 0; }
            else throw std::runtime_error("unknown option " + a);
        }
        if (candles.empty() || signals.empty()) { usage(); return 2; }
        if (c.cutoff_us > plbt::kResearchCutoffUs)
            throw std::runtime_error("--cutoff-us cannot be later than 2026-07-01T00:00:00Z");

        auto cm = plbt::load_candles(candles, c);
        auto sg = plbt::load_signals(signals, c);
        plbt::FundingMap fm;
        if (!funding.empty()) fm = plbt::load_funding(funding, c);

        auto r = plbt::run(cm, sg, fm, c);
        write_trades(out_dir + "/trades.csv", r.trades);
        std::ofstream js(out_dir + "/summary.json");
        if (!js) throw std::runtime_error("cannot write summary.json");
        write_summary(js, r, c);
        write_summary(std::cout, r, c);
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
