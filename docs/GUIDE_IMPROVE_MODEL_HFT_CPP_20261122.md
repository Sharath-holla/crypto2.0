# Owner Guide: Improving the Model, Training on the Mac, HFT, and C++

Written 22 Nov 2026 (IST) in plain language. The detailed technical evidence is in
`docs/reviews/PROJECT_REVIEW_20261121.md`.

---

## 1. Basic words

| Word | Meaning | Example |
|---|---|---|
| **bps** (basis point) | 1 bps = 0.01%. 100 bps = 1% | 14 bps = 0.14% |
| **Edge** | How much the model's prediction is right on average, before costs | 2 bps = 0.02% |
| **Cost** | Fees + slippage for one round trip (buy + sell) | ~14 bps with market orders |
| **IC** | How well predictions line up with real moves (0 = random, 1 = perfect) | Good trading models: 0.02–0.05 |
| **Fold** | One train/test time window in walk-forward testing | We trained 9 of 16 |
| **Horizon** | How far ahead the model predicts | Current model: 60 minutes |
| **Taker / market order** | Buy now at whatever price is offered | Expensive |
| **Maker / limit order** | Wait at your chosen price | Cheaper, but may not fill |

---

## 2. Why the current model does not make money

A trade only makes money when **edge > cost**.

| | % | On a $1,000 trade |
|---|---|---|
| Model's edge | 0.02% (2 bps) | +$0.20 |
| Trading cost | 0.14% (14 bps) | −$1.40 |
| **Net** | | **−$1.20 per trade** |

That is why most folds took **0 trades**: the model correctly decided "not worth it". When it
did trade (folds 1 and 15), results were near zero or negative.

Other problems found in the review:
- Training stopped too early: 1–47 trees out of 500 in 8 of 9 folds, so the model barely learned.
- The calibrator (the step that rescales predictions) flipped sign in some folds.
- Over 1 hour, prices only move about 0.4–1%, so even correct guesses earn very little.

---

## 3. How to improve it

There are only two levers: **make the edge bigger** or **make the cost smaller**.

### 3a. Make the edge bigger

1. **Predict further ahead (24 hours instead of 1 hour).** This is the strongest lead.

   | Horizon | IC | Top-10% confident calls, before costs |
   |---|---|---|
   | 1h | 0.007 | 3.6 bps |
   | 4h | 0.008 | 6.3 bps |
   | 12h | 0.013 | 21.5 bps |
   | **24h** | **0.020** | **39.1 bps** |

   At 24h the confident calls (0.39%) are bigger than the cost (0.14%). Most of that profit came
   from Apr 2024 – Mar 2025, so it is a **lead, not proof**.

2. **Rank coins against each other** ("SOL beats ADA today") instead of guessing whether the
   whole market goes up or down. That removes the hardest part to predict.

3. **Add new information**, not just more price features:
   - funding rates (what futures traders pay each other)
   - open interest (how many futures positions are open)
   - liquidations (forced closures of leveraged positions)
   - long/short ratios

4. **Fix the training settings:** use a fixed tree count or a higher learning rate, predict
   returns relative to other coins or scaled by volatility, try a ranking objective, and remove the
   calibrator when predictions are tiny.

### 3b. Make the cost smaller

- Use **limit (maker) orders**: about 0.05% per round trip instead of about 0.14%, nearly 3×
  cheaper.
- Note: the config assumes a 4 bps taker fee per side. Binance's regular rate is 5 bps taker /
  2 bps maker, so the current cost assumption is slightly optimistic.

### 3c. Order of work

| Step | What | Where | Cost |
|---|---|---|---|
| 1 | Proper 24h test (validation-only threshold, non-overlapping trades, funding, taker + maker costs) | Mac | Free, ~2–3 h |
| 2 | Fix training settings + coin ranking | Mac | Free |
| 3 | Add funding / open-interest / liquidation data | Mac | Free |
| 4 | Full 16-fold training of **one** good spec | Cloud GPU | Paid, only after passing the checklist |

### 3d. Checklist before spending money on GPUs

On past test windows (never the holdout):
- Net profit at 1.0× cost in **≥ 10 of 16 folds**
- Still profitable at **1.5× cost**
- **≥ 300** non-overlapping trades in total, ≥ 30 in each fold that trades
- Statistically significant (t-stat ≥ 2, Deflated Sharpe > 0)
- IC > 0 in ≥ 11 of 16 folds and beats Ridge **on test data**
- No single coin > 25% or single quarter > 30% of total profit
- Max drawdown < 3× average monthly profit
- Calibrator slope positive and between 0.3 and 3 in every fold

---

## 4. Training on the Mac

**It will not damage the laptop.** macOS slows the chip down if it gets too hot instead of
letting it break. The horizon test already ran on this Mac for about 2.5 hours.

| Effect | What happens | Fix |
|---|---|---|
| Heat / fan | Warm, fan may be loud | Normal |
| Speed | Other apps slower | Light work is fine |
| Battery | Drains fast | Keep plugged in |
| Memory | Uses much of the 16 GB | Close Chrome and other big apps |

**Can run on the Mac:** research tests with fewer coins, hourly data and lighter settings.
**Cannot run on the Mac:** full training (about 12 GB peak; the kit asks for 48 GB). Use the
cloud GPU for that, only after an idea passes the checklist.

Safe way to run:
1. Plug in the charger and keep the lid open.
2. Run in the background and keep the Mac awake:
   `caffeinate -i nice -n 10 .venv/bin/python scripts/research/horizon_probe.py ...`
3. Limit CPU threads (for example `OMP_NUM_THREADS=6`) so the laptop stays usable.
4. Save results as you go; stopping halfway loses nothing.
5. Best time: overnight.

---

## 5. Full HFT: what it really takes

| | Current system | True HFT |
|---|---|---|
| Decision speed | Every 5 minutes | Microseconds |
| Holding time | Hours to a day | Milliseconds to seconds |
| Data | 5-minute candles | Every order book change |
| Profit per trade | Aims for 0.5–2% | 0.001–0.01%, thousands of trades a day |
| Where it runs | Mac / cloud | Server next to the exchange (Binance runs in AWS Tokyo) |
| Language | Python | C++ / Rust, sometimes FPGA hardware |
| Competitors | Retail, slower funds | Jump, Wintermute, Citadel and similar firms |

What you would need:
1. **Location:** a server in AWS Tokyo. From India it is about 100 ms to Binance; top firms are
   under 1 ms.
2. **Near-zero fees:** Binance VIP / market-maker tiers, which need very large monthly volume.
3. **Order book data:** every bid and ask, recorded 24/7 (terabytes).
4. **Fast code:** C++ or Rust.
5. **A strategy:** usually market making (quote both sides, earn the spread, avoid being run over
   on fast moves).
6. **Money:** about $10k–$100k+ trading capital, plus $200–2,000/month in servers.

### Realistic path

| Stage | What | Speed | Cost |
|---|---|---|---|
| 1. Now | Make the current model profitable (24h or 4h horizon) | Hours | Free (Mac) |
| 2. Medium frequency | 1–5 min decisions, limit orders, order book features | Seconds | ~$20–50/month |
| 3. Low latency | C++ bot on an AWS Tokyo server, small-money market-making tests | Milliseconds | ~$100–300/month |
| 4. True HFT | VIP fees, special hardware, a team | Microseconds | Firm-level |

Stages 1–2 are where one person can realistically make money. Stage 3 is a good learning project
after the first model is profitable. Stage 4 is a business, not a solo project.

Free things to learn now: how an order book works (bid, ask, spread, depth), market-making basics
(search "Avellaneda-Stoikov"), and recording Binance order book data.

---

## 6. Using your C++ knowledge

**Best split: train in Python, run predictions in C++.**

Python has all the research tools (pandas, LightGBM, walk-forward testing) and already holds the
whole pipeline. LightGBM itself is written in C++, so a model trained in Python can be loaded and
run from C++ with the same results.

| Option | How | Recommended? |
|---|---|---|
| A. Train in Python, predict in C++ | Export model to `model.txt`, load with the LightGBM C API | **Yes** |
| B. Train with the LightGBM command-line tool (C++) | `lightgbm config=train.conf` on a CSV | OK for learning |
| C. Write everything in C++ | Rebuild data, features, backtests | No: months of work, easy to make mistakes |

### Step 1: install LightGBM for C++ (Mac)

```bash
brew install lightgbm cmake
```

### Step 2: export a trained model from Python

The saved `model.joblib` files are `Phase7ModelBundle` objects. Tested on fold 3 on 22 Nov:

```bash
cd ~/Projects/crypto2.0
PYTHONPATH=src .venv/bin/python -c "
import joblib, json, sys
b = joblib.load(sys.argv[1])
est = b.estimators['global']                 # G0 models have one 'global' LightGBM
est.booster_.save_model('model.txt')         # C++-readable text model
json.dump(list(b.feature_columns), open('features.json', 'w'))
" /path/to/model.joblib
```

### Step 3: predict from C++

```cpp
// predict.cpp
#include <LightGBM/c_api.h>
#include <cstdio>
#include <vector>

int main() {
    BoosterHandle booster;
    int iterations = 0;
    if (LGBM_BoosterCreateFromModelfile("model.txt", &iterations, &booster) != 0) {
        std::printf("load failed: %s\n", LGBM_GetLastError());
        return 1;
    }

    const int n_features = 109;              // must match features.json, same order
    std::vector<double> x(n_features, 0.0);  // fill with live feature values

    int64_t out_len = 0;
    double prediction = 0.0;
    LGBM_BoosterPredictForMat(booster, x.data(), C_API_DTYPE_FLOAT64,
                              1, n_features, 1,              // 1 row, row-major
                              C_API_PREDICT_NORMAL, 0, -1, "",
                              &out_len, &prediction);
    std::printf("predicted return: %.6f\n", prediction);

    LGBM_BoosterFree(booster);
    return 0;
}
```

Build and run:

```bash
clang++ -std=c++17 -O2 predict.cpp \
  -I"$(brew --prefix)/include" -L"$(brew --prefix)/lib" -l_lightgbm -o predict
./predict
```

### Important cautions

- **Features must match exactly.** The C++ program must compute all 109 features in the same order
  and the same way as Python. This is the hardest and riskiest part. Always compare C++ outputs
  with Python outputs on the same rows before trusting them.
- **Apply the same post-processing.** Calibration and any symbol/cluster corrections done in Python
  must be repeated in C++.
- **Don't port the current 60m model to production.** It has no edge. Use C++ first as a learning
  exercise, then for the real model once it passes the checklist.
- **C++ speed only matters at Stage 3+.** At 5-minute or 24-hour decisions, Python is fast
  enough.

### Where C++ fits in a live bot (Stage 3)

| Part | C++ libraries |
|---|---|
| Live market data (WebSocket) | Boost.Beast or websocketpp |
| Fast JSON parsing | simdjson |
| Order book in memory | Your own arrays/maps |
| Features + prediction | Your code + LightGBM C API |
| Sending signed orders | libcurl + OpenSSL (HMAC-SHA256 signatures) |
| Risk checks | Your code: max position, daily loss stop, kill switch |

---

## 7. Next actions

1. Run the 24h test on the Mac (free, ~2–3 h).
2. Delete RunPod volume `kz9axr9t9v` in the RunPod dashboard (models are already on the Mac).
3. Optional learning: export a model and run the C++ example above.
