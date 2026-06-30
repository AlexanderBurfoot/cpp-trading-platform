/**
 * Backtest Runner - Moving Average Crossover Strategy
 * 
 * This program demonstrates the trading platform's backtesting capabilities
 * by running a simple but effective moving average crossover strategy on
 * historical price data.
 * 
 * Strategy: Buy when fast MA crosses above slow MA, sell when it crosses below.
 */

#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
#include <iomanip>
#include <numeric>
#include <chrono>

namespace backtest {

// ============================================================================
// Data Structures
// ============================================================================

struct PriceBar {
    std::string date;
    double open;
    double high;
    double low;
    double close;
    int64_t volume;
};

struct Trade {
    std::string entry_date;
    std::string exit_date;
    double entry_price;
    double exit_price;
    int quantity;
    double pnl;
    double pnl_pct;
    std::string side; // "LONG" or "SHORT"
};

struct BacktestResult {
    // Returns
    double total_return_pct;
    double annualized_return_pct;
    double max_drawdown_pct;

    // Risk metrics
    double sharpe_ratio;
    double sortino_ratio;
    double volatility;

    // Trade statistics
    int total_trades;
    int winning_trades;
    int losing_trades;
    double win_rate;
    double avg_win;
    double avg_loss;
    double profit_factor;
    double avg_trade_pnl;

    // Capital
    double starting_capital;
    double ending_capital;
    double max_capital;
    double min_capital;

    // Trades
    std::vector<Trade> trades;
    std::vector<double> equity_curve;
    std::vector<std::string> equity_dates;
};

// ============================================================================
// CSV Loading
// ============================================================================

std::vector<PriceBar> load_csv(const std::string& filename) {
    std::vector<PriceBar> bars;
    std::ifstream file(filename);

    if (!file.is_open()) {
        std::cerr << "Error: Could not open file " << filename << std::endl;
        return bars;
    }

    std::string line;
    // Skip header
    std::getline(file, line);

    while (std::getline(file, line)) {
        std::stringstream ss(line);
        std::string token;
        PriceBar bar;

        std::getline(ss, bar.date, ',');
        std::getline(ss, token, ',');
        bar.open = std::stod(token);
        std::getline(ss, token, ',');
        bar.high = std::stod(token);
        std::getline(ss, token, ',');
        bar.low = std::stod(token);
        std::getline(ss, token, ',');
        bar.close = std::stod(token);
        std::getline(ss, token, ',');
        bar.volume = std::stoll(token);

        bars.push_back(bar);
    }

    return bars;
}

// ============================================================================
// Technical Indicators
// ============================================================================

std::vector<double> calculate_sma(const std::vector<PriceBar>& bars, int period) {
    std::vector<double> sma(bars.size(), 0.0);

    for (size_t i = period - 1; i < bars.size(); ++i) {
        double sum = 0.0;
        for (int j = 0; j < period; ++j) {
            sum += bars[i - j].close;
        }
        sma[i] = sum / period;
    }

    return sma;
}

std::vector<double> calculate_ema(const std::vector<PriceBar>& bars, int period) {
    std::vector<double> ema(bars.size(), 0.0);
    double multiplier = 2.0 / (period + 1);

    // Start with SMA
    double sum = 0.0;
    for (int i = 0; i < period; ++i) {
        sum += bars[i].close;
    }
    ema[period - 1] = sum / period;

    // Calculate EMA
    for (size_t i = period; i < bars.size(); ++i) {
        ema[i] = (bars[i].close - ema[i - 1]) * multiplier + ema[i - 1];
    }

    return ema;
}

// ============================================================================
// Performance Metrics
// ============================================================================

double calculate_sharpe(const std::vector<double>& returns, double risk_free_rate = 0.02) {
    if (returns.empty()) return 0.0;

    double mean = std::accumulate(returns.begin(), returns.end(), 0.0) / returns.size();
    double daily_rf = risk_free_rate / 252.0;

    double sq_sum = 0.0;
    for (double r : returns) {
        sq_sum += (r - mean) * (r - mean);
    }
    double std_dev = std::sqrt(sq_sum / returns.size());

    if (std_dev == 0.0) return 0.0;
    return (mean - daily_rf) / std_dev * std::sqrt(252.0);
}

double calculate_sortino(const std::vector<double>& returns, double risk_free_rate = 0.02) {
    if (returns.empty()) return 0.0;

    double mean = std::accumulate(returns.begin(), returns.end(), 0.0) / returns.size();
    double daily_rf = risk_free_rate / 252.0;

    // Downside deviation (only negative returns)
    double sq_sum = 0.0;
    int count = 0;
    for (double r : returns) {
        if (r < 0) {
            sq_sum += r * r;
            count++;
        }
    }

    if (count == 0) return 0.0;
    double downside_dev = std::sqrt(sq_sum / count);

    if (downside_dev == 0.0) return 0.0;
    return (mean - daily_rf) / downside_dev * std::sqrt(252.0);
}

double calculate_max_drawdown(const std::vector<double>& equity_curve) {
    if (equity_curve.empty()) return 0.0;

    double max_dd = 0.0;
    double peak = equity_curve[0];

    for (double equity : equity_curve) {
        if (equity > peak) {
            peak = equity;
        }
        double dd = (peak - equity) / peak;
        if (dd > max_dd) {
            max_dd = dd;
        }
    }

    return max_dd * 100.0;
}

// ============================================================================
// Backtesting Engine
// ============================================================================

class MovingAverageCrossover {
public:
    MovingAverageCrossover(int fast_period, int slow_period, bool use_ema = true)
        : fast_period_(fast_period), slow_period_(slow_period), use_ema_(use_ema) {}

    BacktestResult run(const std::vector<PriceBar>& bars, double starting_capital = 100000.0) {
        BacktestResult result;
        result.starting_capital = starting_capital;

        // Calculate moving averages
        std::vector<double> fast_ma, slow_ma;
        if (use_ema_) {
            fast_ma = calculate_ema(bars, fast_period_);
            slow_ma = calculate_ema(bars, slow_period_);
        } else {
            fast_ma = calculate_sma(bars, fast_period_);
            slow_ma = calculate_sma(bars, slow_period_);
        }

        // Trading simulation
        double capital = starting_capital;
        double position_price = 0.0;
        int position = 0; // 0 = flat, positive = long
        std::string entry_date;

        std::vector<double> daily_returns;
        double prev_equity = capital;

        result.equity_curve.push_back(capital);
        result.equity_dates.push_back(bars[0].date);
        result.max_capital = capital;
        result.min_capital = capital;

        // Start after slow MA is valid
        for (size_t i = slow_period_; i < bars.size(); ++i) {
            double current_price = bars[i].close;

            // Check for crossover signals
            bool fast_above_slow = fast_ma[i] > slow_ma[i];
            bool fast_was_below_slow = fast_ma[i - 1] <= slow_ma[i - 1];
            bool fast_below_slow = fast_ma[i] < slow_ma[i];
            bool fast_was_above_slow = fast_ma[i - 1] >= slow_ma[i - 1];

            // Buy signal: fast crosses above slow
            if (position == 0 && fast_above_slow && fast_was_below_slow) {
                int shares = static_cast<int>(capital * 0.95 / current_price); // Use 95% of capital
                if (shares > 0) {
                    position = shares;
                    position_price = current_price;
                    entry_date = bars[i].date;
                    capital -= shares * current_price;
                }
            }
            // Sell signal: fast crosses below slow
            else if (position > 0 && fast_below_slow && fast_was_above_slow) {
                double proceeds = position * current_price;
                double pnl = proceeds - (position * position_price);
                double pnl_pct = (current_price - position_price) / position_price * 100.0;

                Trade trade;
                trade.entry_date = entry_date;
                trade.exit_date = bars[i].date;
                trade.entry_price = position_price;
                trade.exit_price = current_price;
                trade.quantity = position;
                trade.pnl = pnl;
                trade.pnl_pct = pnl_pct;
                trade.side = "LONG";
                result.trades.push_back(trade);

                capital += proceeds;
                position = 0;
                position_price = 0.0;
            }

            // Calculate current equity
            double equity = capital + position * current_price;
            result.equity_curve.push_back(equity);
            result.equity_dates.push_back(bars[i].date);

            // Track daily returns
            if (prev_equity > 0) {
                daily_returns.push_back((equity - prev_equity) / prev_equity);
            }
            prev_equity = equity;

            // Track max/min
            result.max_capital = std::max(result.max_capital, equity);
            result.min_capital = std::min(result.min_capital, equity);
        }

        // Close any open position at the end
        if (position > 0) {
            double final_price = bars.back().close;
            double proceeds = position * final_price;
            double pnl = proceeds - (position * position_price);
            double pnl_pct = (final_price - position_price) / position_price * 100.0;

            Trade trade;
            trade.entry_date = entry_date;
            trade.exit_date = bars.back().date;
            trade.entry_price = position_price;
            trade.exit_price = final_price;
            trade.quantity = position;
            trade.pnl = pnl;
            trade.pnl_pct = pnl_pct;
            trade.side = "LONG";
            result.trades.push_back(trade);

            capital += proceeds;
        }

        // Calculate final metrics
        result.ending_capital = capital;
        result.total_return_pct = (capital - starting_capital) / starting_capital * 100.0;

        // Annualized return (assuming 252 trading days)
        double years = bars.size() / 252.0;
        result.annualized_return_pct =
            (std::pow(capital / starting_capital, 1.0 / years) - 1.0) * 100.0;

        // Risk metrics
        result.sharpe_ratio = calculate_sharpe(daily_returns);
        result.sortino_ratio = calculate_sortino(daily_returns);
        result.max_drawdown_pct = calculate_max_drawdown(result.equity_curve);

        // Volatility (annualized)
        if (!daily_returns.empty()) {
            double mean = std::accumulate(daily_returns.begin(), daily_returns.end(), 0.0) /
                          daily_returns.size();
            double sq_sum = 0.0;
            for (double r : daily_returns) {
                sq_sum += (r - mean) * (r - mean);
            }
            result.volatility = std::sqrt(sq_sum / daily_returns.size()) * std::sqrt(252.0) * 100.0;
        }

        // Trade statistics
        result.total_trades = result.trades.size();
        result.winning_trades = 0;
        result.losing_trades = 0;
        double total_wins = 0.0;
        double total_losses = 0.0;

        for (const auto& trade : result.trades) {
            if (trade.pnl > 0) {
                result.winning_trades++;
                total_wins += trade.pnl;
            } else {
                result.losing_trades++;
                total_losses += std::abs(trade.pnl);
            }
        }

        result.win_rate = result.total_trades > 0
                              ? (double)result.winning_trades / result.total_trades * 100.0
                              : 0.0;
        result.avg_win = result.winning_trades > 0 ? total_wins / result.winning_trades : 0.0;
        result.avg_loss = result.losing_trades > 0 ? total_losses / result.losing_trades : 0.0;
        result.profit_factor = total_losses > 0 ? total_wins / total_losses : 0.0;
        result.avg_trade_pnl =
            result.total_trades > 0
                ? (result.ending_capital - starting_capital) / result.total_trades
                : 0.0;

        return result;
    }

private:
    int fast_period_;
    int slow_period_;
    bool use_ema_;
};

// ============================================================================
// Output Functions
// ============================================================================

void print_results(const BacktestResult& result, const std::string& symbol,
                   const std::string& start_date, const std::string& end_date) {
    std::cout << "\n";
    std::cout << "╔══════════════════════════════════════════════════════════════════╗\n";
    std::cout << "║            BACKTEST RESULTS: Moving Average Crossover            ║\n";
    std::cout << "╠══════════════════════════════════════════════════════════════════╣\n";
    std::cout << "║  Symbol: " << std::left << std::setw(56) << symbol << "║\n";
    std::cout << "║  Period: " << start_date << " to " << std::setw(42) << end_date << "║\n";
    std::cout << "╠══════════════════════════════════════════════════════════════════╣\n";
    std::cout << "║                         PERFORMANCE                              ║\n";
    std::cout << "╠══════════════════════════════════════════════════════════════════╣\n";

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "║  Starting Capital:     $" << std::setw(15) << result.starting_capital
              << "                       ║\n";
    std::cout << "║  Ending Capital:       $" << std::setw(15) << result.ending_capital
              << "                       ║\n";
    std::cout << "║  Total Return:         " << std::setw(15) << result.total_return_pct
              << "%                      ║\n";
    std::cout << "║  Annualized Return:    " << std::setw(15) << result.annualized_return_pct
              << "%                      ║\n";
    std::cout << "║  Max Drawdown:         " << std::setw(15) << result.max_drawdown_pct
              << "%                      ║\n";

    std::cout << "╠══════════════════════════════════════════════════════════════════╣\n";
    std::cout << "║                        RISK METRICS                              ║\n";
    std::cout << "╠══════════════════════════════════════════════════════════════════╣\n";

    std::cout << "║  Sharpe Ratio:         " << std::setw(16) << result.sharpe_ratio
              << "                       ║\n";
    std::cout << "║  Sortino Ratio:        " << std::setw(16) << result.sortino_ratio
              << "                       ║\n";
    std::cout << "║  Volatility (ann.):    " << std::setw(15) << result.volatility
              << "%                      ║\n";

    std::cout << "╠══════════════════════════════════════════════════════════════════╣\n";
    std::cout << "║                      TRADE STATISTICS                            ║\n";
    std::cout << "╠══════════════════════════════════════════════════════════════════╣\n";

    std::cout << "║  Total Trades:         " << std::setw(16) << result.total_trades
              << "                       ║\n";
    std::cout << "║  Winning Trades:       " << std::setw(16) << result.winning_trades
              << "                       ║\n";
    std::cout << "║  Losing Trades:        " << std::setw(16) << result.losing_trades
              << "                       ║\n";
    std::cout << "║  Win Rate:             " << std::setw(15) << result.win_rate
              << "%                      ║\n";
    std::cout << "║  Avg Win:              $" << std::setw(15) << result.avg_win
              << "                       ║\n";
    std::cout << "║  Avg Loss:             $" << std::setw(15) << result.avg_loss
              << "                       ║\n";
    std::cout << "║  Profit Factor:        " << std::setw(16) << result.profit_factor
              << "                       ║\n";
    std::cout << "║  Avg Trade P&L:        $" << std::setw(15) << result.avg_trade_pnl
              << "                       ║\n";

    std::cout << "╚══════════════════════════════════════════════════════════════════╝\n";
}

void save_equity_curve(const BacktestResult& result, const std::string& filename) {
    std::ofstream file(filename);
    if (!file.is_open()) {
        std::cerr << "Error: Could not create " << filename << std::endl;
        return;
    }

    file << "date,equity\n";
    for (size_t i = 0; i < result.equity_curve.size(); ++i) {
        file << result.equity_dates[i] << "," << std::fixed << std::setprecision(2)
             << result.equity_curve[i] << "\n";
    }

    std::cout << "\n✓ Equity curve saved to: " << filename << "\n";
}

void save_trades(const BacktestResult& result, const std::string& filename) {
    std::ofstream file(filename);
    if (!file.is_open()) {
        std::cerr << "Error: Could not create " << filename << std::endl;
        return;
    }

    file << "entry_date,exit_date,side,quantity,entry_price,exit_price,pnl,pnl_pct\n";
    for (const auto& trade : result.trades) {
        file << trade.entry_date << "," << trade.exit_date << "," << trade.side << ","
             << trade.quantity << "," << std::fixed << std::setprecision(2) << trade.entry_price
             << "," << trade.exit_price << "," << trade.pnl << "," << std::setprecision(2)
             << trade.pnl_pct << "\n";
    }

    std::cout << "✓ Trade log saved to: " << filename << "\n";
}

void print_recent_trades(const BacktestResult& result, int count = 5) {
    std::cout << "\n┌─────────────────────────────────────────────────────────────────┐\n";
    std::cout << "│                      RECENT TRADES                              │\n";
    std::cout << "├────────────┬────────────┬────────┬──────────┬──────────┬────────┤\n";
    std::cout << "│   Entry    │    Exit    │  Side  │  Entry $ │  Exit $  │  P&L % │\n";
    std::cout << "├────────────┼────────────┼────────┼──────────┼──────────┼────────┤\n";

    int start = std::max(0, (int)result.trades.size() - count);
    for (size_t i = start; i < result.trades.size(); ++i) {
        const auto& t = result.trades[i];
        std::cout << "│ " << std::setw(10) << t.entry_date << " │ " << std::setw(10) << t.exit_date
                  << " │ " << std::setw(6) << t.side << " │ " << std::setw(8) << std::fixed
                  << std::setprecision(2) << t.entry_price << " │ " << std::setw(8) << t.exit_price
                  << " │ " << std::setw(6) << (t.pnl_pct >= 0 ? "+" : "") << t.pnl_pct << " │\n";
    }
    std::cout << "└────────────┴────────────┴────────┴──────────┴──────────┴────────┘\n";
}

} // namespace backtest

// ============================================================================
// Main
// ============================================================================

int main(int argc, char* argv[]) {
    std::cout << "\n";
    std::cout << "═══════════════════════════════════════════════════════════════════\n";
    std::cout << "              TRADING PLATFORM - BACKTEST RUNNER                   \n";
    std::cout << "═══════════════════════════════════════════════════════════════════\n";

    // Configuration
    std::string data_file = "data/aapl_2023.csv";
    std::string symbol = "AAPL";
    int fast_period = 10;
    int slow_period = 30;
    double starting_capital = 100000.0;

    auto print_usage = [&](std::ostream& out) {
        out << "Usage: " << argv[0]
            << " [data_file] [symbol] [fast_period] [slow_period] [starting_capital]\n"
            << "  data_file         CSV path (default: data/aapl_2023.csv)\n"
            << "  symbol            ticker (default: AAPL)\n"
            << "  fast_period       fast MA period, integer > 0 (default: 10)\n"
            << "  slow_period       slow MA period, integer > fast_period (default: 30)\n"
            << "  starting_capital  dollars, number > 0 (default: 100000)\n";
    };

    // Parse command line arguments
    if (argc > 1) {
        std::string a1 = argv[1];
        if (a1 == "-h" || a1 == "--help") {
            print_usage(std::cout);
            return 0;
        }
        data_file = a1;
    }
    if (argc > 2) symbol = argv[2];
    try {
        if (argc > 3) fast_period = std::stoi(argv[3]);
        if (argc > 4) slow_period = std::stoi(argv[4]);
        if (argc > 5) starting_capital = std::stod(argv[5]);
    } catch (const std::exception& e) {
        std::cerr << "Error: could not parse numeric argument (" << e.what() << ")\n\n";
        print_usage(std::cerr);
        return 1;
    }
    if (fast_period <= 0 || slow_period <= fast_period || starting_capital <= 0) {
        std::cerr << "Error: invalid argument values.\n\n";
        print_usage(std::cerr);
        return 1;
    }

    std::cout << "\nConfiguration:\n";
    std::cout << "  Data file:        " << data_file << "\n";
    std::cout << "  Symbol:           " << symbol << "\n";
    std::cout << "  Fast MA period:   " << fast_period << "\n";
    std::cout << "  Slow MA period:   " << slow_period << "\n";
    std::cout << "  Starting capital: $" << std::fixed << std::setprecision(2) << starting_capital
              << "\n";

    // Load data
    std::cout << "\nLoading price data...\n";
    auto bars = backtest::load_csv(data_file);

    if (bars.empty()) {
        std::cerr << "Error: No data loaded. Check file path.\n";
        return 1;
    }

    std::cout << "  Loaded " << bars.size() << " price bars\n";
    std::cout << "  Date range: " << bars.front().date << " to " << bars.back().date << "\n";

    // Run backtest
    std::cout << "\nRunning backtest...\n";
    auto start_time = std::chrono::high_resolution_clock::now();

    backtest::MovingAverageCrossover strategy(fast_period, slow_period, true);
    auto result = strategy.run(bars, starting_capital);

    auto end_time = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time);

    std::cout << "  Completed in " << duration.count() << "ms\n";

    // Print results
    backtest::print_results(result, symbol, bars.front().date, bars.back().date);

    // Print recent trades
    backtest::print_recent_trades(result, 5);

    // Save output files
    std::cout << "\nSaving results...\n";
    backtest::save_equity_curve(result, "results/equity_curve.csv");
    backtest::save_trades(result, "results/trades.csv");

    std::cout << "\n═══════════════════════════════════════════════════════════════════\n";
    std::cout << "                      BACKTEST COMPLETE                            \n";
    std::cout << "═══════════════════════════════════════════════════════════════════\n\n";

    return 0;
}
