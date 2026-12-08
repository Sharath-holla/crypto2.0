# C++ P&L Backtester (Crypto 3.0)

A fast, dependency-free C++17 engine that replays model decisions
(`LONG` / `SHORT` / `NO_TRADE`) against historical candles and reports P&L
after costs, latency, funding and Indian tax, next to a random-direction
baseline. It follows the timing rules in `docs/BACKTESTING.md`.

**Research only.** No exchange, account or order access. Results are
diagnostics, not a profitability claim.

## Build (Tokyo server or any Linux box)

```bash
sudo apt-get install -y g++ cmake        # Ubuntu/Debian
cd cpp/pl_backtester
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
(cd build && ctest --output-on-failure)
```

The binary is `build/pl_backtest`. Copy it, or build on the server itself so
it matches the server's CPU and libc.

## Inputs

All timestamps are integer microseconds since the Unix epoch, UTC.

| File | Required columns | Notes |
| --- | --- | --- |
| `--candles` | `symbol,open_time_us,open` | Extra columns are ignored. Duplicate bars are rejected. |
| `--signals` | `symbol,feature_time_us,decision` | `feature_time_us` is the close of the signal bar. `decision` is `LONG`, `SHORT` or `NO_TRADE`. |
| `--funding` (optional) | `symbol,funding_time_us,funding_rate` | Positive rate: longs pay shorts. Events in `(entry, exit]` apply. |

Any row at or after **2026-07-01T00:00:00Z** makes the run fail. July and the
August holdout stay unused. `--cutoff-us` can lower the cutoff, never raise it.

## Run

```bash
./build/pl_backtest \
  --candles candles_5m.csv \
  --signals predictions.csv \
  --funding funding.csv \
  --horizon-minutes 60 --latency-ms 1000 \
  --out-dir results/
```

Outputs are `summary.json` (also printed) and `trades.csv`, with one row per
executed trade.

## What is modelled

- **Entry and exit.** Entry is the first candle open in
  `[feature_time + latency, + 1 bar)`. Exit is the first open in
  `[entry + horizon, + 1 bar)`. If a bar is missing, the trade is skipped and
  counted. Gaps are never filled.
- **Positions.** One open position per symbol, with a fixed USDT notional per
  trade. There is no leverage or compounding. Overlapping signals are skipped.
- **Costs.** Defaults match `configs/phase7` high liquidity: 4 bps taker per
  side, 1 bp round-trip spread and 1 bp slippage per side, for 11 bps per round
  trip. Use `--cost-multiplier 1.5|2|3` for stress tests.
- **Latency.** The default `--latency-ms 1000` pushes entry to the next bar
  open. Set it to 0 to match the Phase 4 reference timing.
- **Indian tax (assumption, configurable).**
  - 30% is charged on each profitable trade. Losses are taxed at 0 and cannot
    be set off against gains (s.115BBH).
  - `--cess-rate 0.04` adds the 4% cess.
  - 1% TDS is charged on the sell leg: the exit for a long, the entry for a
    short (s.194S). TDS is reported separately as cash withheld and credited
    against tax in `tax_due_after_tds_credit_usdt`. A negative value means a
    refund is expected.
  - Whether and how these rules apply to offshore perpetual futures is not
    settled. Confirm with a tax professional before relying on them.
- **Random baseline.** The baseline uses the same trades, timestamps, costs
  and tax as the strategy, but picks each direction by coin flip. It runs
  `--random-runs` times (default 1000, seed 42).
  `fraction_beating_strategy` is the share of random runs that did at least as
  well as the strategy after tax. Close to 0 is good. Around 0.5 means no
  edge.

## Limitations

- Prices are parsed as `double`. Source decimals are preserved in the input
  files, but the arithmetic here is not exact-decimal.
- Bar data cannot model queue position, partial fills, depth, market impact
  or latency variance.
- Funding uses an interpolated mark between the entry and exit prices.
