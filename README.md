# C++ Trading Platform

[![CI](https://github.com/ABurfoot/cpp-trading-platform/actions/workflows/ci.yml/badge.svg)](https://github.com/ABurfoot/cpp-trading-platform/actions/workflows/ci.yml)

A header-only C++20 library for building and backtesting trading systems — order book, order manager with pre-trade risk, pricing & Greeks, hedging, smart order routing, and a backtest engine. A sandbox/learning project, not production software.

## Features

- **Order Book** — full-depth book with O(1) top-of-book, lock-free snapshot reads, imbalance/VWAP/depth analytics
- **Order Management** — order manager with a pre-trade **risk layer** (position, order-size, value, loss, and rate limits)
- **Pricing & Greeks** — Black–Scholes pricing and Greeks (delta, gamma, vega, theta, rho, vanna, volga), implied vol, mid-price microstructure model, ETF NAV
- **Execution Algos** — TWAP, VWAP, and POV scheduling
- **Hedging** — delta hedging engine with a pluggable hedge calculator
- **Smart Order Routing** — venue manager and routing strategies
- **Backtesting** — event-driven engine with a cost model (commission, slippage, spread, market impact) and fill simulation
- **Risk Analytics** — historical/parametric/Monte-Carlo VaR, Expected Shortfall, stress testing
- **Portfolio** — mean-variance optimizer, risk parity, rebalancer
- **Performance & Attribution** — returns, risk metrics, P&L attribution, TCA
- **Signals & ML** — feature pipeline, signal combiner, and lightweight ML models (see below)
- **Historical Data** — CSV reader, bar aggregation, corporate-action adjustments, trading calendar
- **Infrastructure** — lock-free SPSC/MPSC queues, SeqLock, object pool; latency profiling; metrics, health checks, anomaly detection; shadow/paper-trading harness

## Tech Stack

- **Language:** C++20 (header-only)
- **Build:** CMake 3.16+
- **Dependencies:** none beyond the standard library and pthreads
- **CI:** GitHub Actions — GCC and Clang on Linux, Clang on macOS, warnings treated as errors

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

Binaries land in `build/bin/`. Tests and the example build by default; pass `-DBUILD_TESTS=OFF` to skip them.

### Use it from another CMake project

```sh
cmake -B build -DCMAKE_INSTALL_PREFIX=/usr/local
cmake --build build --target install
```

```cmake
find_package(trading_platform REQUIRED)
target_link_libraries(my_app PRIVATE trading::trading_lib)
```

## Usage

### Example market maker

```sh
./build/bin/trading_example
```

Spins up a toy market-making loop against a synthetic order book.

### Backtester (CLI)

```sh
# <file> <symbol> <fast_period> <slow_period> <starting_capital>  (all optional)
./build/bin/backtest_runner data/AAPL_5y.csv AAPL 10 30 100000
```

Runs a moving-average crossover on CSV OHLCV data (buy when the fast MA crosses
above the slow MA, sell when it crosses below).

## Project Structure

```
include/trading/
  types.hpp  order_book.hpp  order_manager.hpp  platform.hpp
  market_data.hpp  gateway.hpp  risk.hpp  lockfree.hpp
  pricing/      quoting/       hedging/      routing/
  execution/    historical/    backtest/     strategy/
  risk/         portfolio/     analytics/    attribution/
  ml/           signals/       simulation/   shadow/
  observability/ latency/      config/       reference/
  demo/

tests/      one test_*.cpp per module (25 suites)
tools/      backtest_runner CLI
examples/   main.cpp — market-maker example
data/       sample OHLCV CSVs (AAPL)
config/     alpaca.example.json — copy to alpaca.json and fill in
cmake/      package config templates
```

## ML Models

The `ml/` module provides lightweight, dependency-free models implemented from scratch:

| Model                | Type            |
|----------------------|-----------------|
| Linear Regression    | Traditional ML  |
| Logistic Regression  | Traditional ML  |
| Decision Tree        | Traditional ML  |
| Random Forest        | Ensemble        |
| Online SGD           | Online learning |

These are intended for experimentation and feature/signal research, not as a
deep-learning stack.

## Testing

```sh
ctest --test-dir build --output-on-failure
```

25 suites run green on Linux and macOS. Test targets are built with assertions
enabled even in Release (`-UNDEBUG`), so the suite verifies real behavior; CI
additionally builds with `-DTRADING_WERROR=ON` (warnings as errors).

## Known rough edges

- `hedging/hedge_calculator.hpp` — gamma hedging with options is a TODO; the engine hedges delta only.
- The hedging engine prices off the last underlying price (a synthesized top-of-book), not a live L2 book.
- The gateway is a scaffold. `config/alpaca.example.json` is a placeholder — no live venue connector is wired up yet.

## Disclaimer

For educational purposes only. Not financial advice, and not production trading
software. Do your own research before risking capital.

## License

MIT. See [`LICENSE`](LICENSE).
