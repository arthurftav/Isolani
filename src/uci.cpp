#include "uci.hpp"

#include "movegen.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <exception>
#include <iostream>
#include <new>
#include <sstream>
#include <system_error>

namespace uc {
namespace {

constexpr const char* STARTPOS_FEN =
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

constexpr const char* ENGINE_NAME = "Isolani 3.0";
constexpr const char* ENGINE_AUTHOR = "Isolani contributors";

constexpr std::size_t MIN_HASH_MB = 1;
constexpr std::size_t MAX_HASH_MB = 2048;

/// Splits on whitespace.  Empty tokens are dropped, so runs of spaces and a
/// trailing CR (Windows line endings) are harmless.
std::vector<std::string> split_tokens(std::string_view line) {
    std::vector<std::string> tokens;

    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
        const std::size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
        if (i > start) tokens.emplace_back(line.substr(start, i - start));
    }

    return tokens;
}

bool parse_i64(const std::string& text, std::int64_t& value) noexcept {
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto result = std::from_chars(begin, end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

}  // namespace

UCI::UCI() : UCI(std::cin, std::cout) {}

UCI::UCI(std::istream& in, std::ostream& out) : in_(in), out_(out) {
    search_ = std::make_unique<Search>(board_, tt_);
    search_->set_stop_flag(&stop_flag_);
    board_.set_fen(STARTPOS_FEN);
}

UCI::~UCI() { stop_and_wait(); }

int UCI::run() {
    std::string line;

    while (std::getline(in_, line)) {
        if (!execute_line(line)) break;
    }

    // EOF without `quit`: do not leave a search thread running.
    stop_and_wait();
    return 0;
}

bool UCI::execute_line(std::string_view line) {
    const std::vector<std::string> tokens = split_tokens(line);
    if (tokens.empty()) return true;

    const std::string& command = tokens.front();

    if (command == "uci") {
        cmd_uci();
    } else if (command == "isready") {
        // Must answer even while a search is running: the GUI uses it as a
        // keep-alive and to check that the engine is not wedged.
        print("readyok");
    } else if (command == "setoption") {
        cmd_setoption(tokens);
    } else if (command == "ucinewgame") {
        cmd_ucinewgame();
    } else if (command == "position") {
        cmd_position(tokens);
    } else if (command == "go") {
        cmd_go(tokens);
    } else if (command == "stop") {
        cmd_stop();
    } else if (command == "quit") {
        stop_and_wait();
        return false;
    } else if (command == "ponderhit") {
        if (searching_.load(std::memory_order_acquire)) search_->ponderhit();
    } else if (command == "debug" || command == "register") {
        // Accepted for compatibility; nothing to do.
    } else {
        print("info string unknown command: " + command);
    }

    return true;
}

void UCI::wait() {
    if (thread_.joinable()) thread_.join();
    searching_.store(false, std::memory_order_release);
}

void UCI::stop_and_wait() {
    stop_flag_.store(true, std::memory_order_release);
    wait();
}

void UCI::print(std::string line) {
    line.push_back('\n');
    std::lock_guard<std::mutex> lock(out_mutex_);
    out_ << line;
    out_.flush();
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

void UCI::cmd_uci() {
    print(std::string("id name ") + ENGINE_NAME);
    print(std::string("id author ") + ENGINE_AUTHOR);
    print("option name Hash type spin default " + std::to_string(DEFAULT_HASH_MB) + " min " +
          std::to_string(MIN_HASH_MB) + " max " + std::to_string(MAX_HASH_MB));
    print("option name Threads type spin default 1 min " + std::to_string(MIN_THREADS) +
          " max " + std::to_string(MAX_THREADS));
    print("option name OwnBook type check default false");
    print("option name BookFile type string default ");
    print("option name Ponder type check default false");
    print("option name UseNNUE type check default true");
    print("option name EvalFile type string default ");
    print("uciok");
}

void UCI::cmd_setoption(const Tokens& tokens) {
    const auto name_it = std::find(tokens.begin(), tokens.end(), "name");
    const auto value_it = std::find(tokens.begin(), tokens.end(), "value");

    if (name_it == tokens.end() || value_it == tokens.end() || name_it > value_it) return;

    std::string name;
    for (auto it = name_it + 1; it != value_it; ++it) {
        if (!name.empty()) name += ' ';
        name += *it;
    }

    std::string value;
    for (auto it = value_it + 1; it != tokens.end(); ++it) {
        if (!value.empty()) value += ' ';
        value += *it;
    }

    if (name == "OwnBook") {
        stop_and_wait();
        own_book_ = value == "true" || value == "True" || value == "1";
        return;
    }

    if (name == "Ponder") {
        stop_and_wait();
        ponder_ = value == "true" || value == "True" || value == "1";
        return;
    }

    if (name == "Threads") {
        std::int64_t requested = 0;
        if (!parse_i64(value, requested)) return;
        const int clamped = static_cast<int>(
            std::clamp<std::int64_t>(requested, MIN_THREADS, MAX_THREADS));
        stop_and_wait();
        threads_ = clamped;
        return;
    }

    if (name == "BookFile") {
        stop_and_wait();
        opening_book_.clear();
        if (!value.empty()) {
            opening_book_.load(value);
            own_book_ = true;
        } else {
            own_book_ = false;
        }
        return;
    }

    if (name == "UseNNUE") {
        stop_and_wait();
        nnue::set_enabled(value == "true" || value == "True" || value == "1");
        return;
    }

    if (name == "EvalFile") {
        stop_and_wait();
        if (value.empty()) {
            nnue::clear_network();
        } else if (nnue::load_network(value)) {
            (void)board_.current_accumulator();
        } else {
            print("info string failed to load NNUE network: " + value);
        }
        return;
    }

    if (name != "Hash") return;

    std::int64_t megabytes = 0;
    if (!parse_i64(value, megabytes)) return;

    const std::size_t clamped = static_cast<std::size_t>(
        std::clamp<std::int64_t>(megabytes, static_cast<std::int64_t>(MIN_HASH_MB),
                                 static_cast<std::int64_t>(MAX_HASH_MB)));

    // A search cannot survive its table being reallocated underneath it.
    stop_and_wait();

    try {
        tt_.resize(clamped);
        hash_mb_ = clamped;
    } catch (const std::bad_alloc&) {
        print("info string failed to allocate " + std::to_string(clamped) + " MB for Hash");
    }
}

void UCI::cmd_ucinewgame() {
    stop_and_wait();

    tt_.clear();
    history_.clear();
    search_->prepare_search(true);
    search_->clear_game_history();
    for (const auto& helper : helper_searches_) {
        helper->prepare_search(true);
        helper->clear_game_history();
    }
}

void UCI::cmd_position(const Tokens& tokens) {
    // `position` during a search is illegal per the protocol; if a GUI sends it
    // anyway, end the search first rather than corrupt the board under it.
    stop_and_wait();

    std::size_t index = 1;
    std::string fen;

    if (index < tokens.size() && tokens[index] == "startpos") {
        fen = STARTPOS_FEN;
        ++index;
    } else if (index < tokens.size() && tokens[index] == "fen") {
        ++index;
        while (index < tokens.size() && tokens[index] != "moves") {
            if (!fen.empty()) fen += ' ';
            fen += tokens[index];
            ++index;
        }
    } else {
        return;
    }

    if (!board_.set_fen(fen)) {
        print("info string invalid FEN: " + fen);
        return;
    }

    // Keys of every position from the start of the game up to, but not
    // including, the current one.  This is what lets the search see repetitions
    // that happened before the root.
    history_.clear();
    history_.push_back(board_.key());

    if (index < tokens.size() && tokens[index] == "moves") {
        for (++index; index < tokens.size(); ++index) {
            if (!apply_move(tokens[index])) {
                print("info string illegal move in position: " + tokens[index]);
                break;
            }
        }
    }

    // The last recorded key is the root position itself; the search adds it.
    if (!history_.empty()) history_.pop_back();
}

bool UCI::apply_move(const std::string& text) {
    if (text.size() < 4) return false;

    const Square from = parse_square(std::string_view(text).substr(0, 2));
    const Square to = parse_square(std::string_view(text).substr(2, 2));
    if (from == Square::None || to == Square::None) return false;

    const PieceType promotion =
        text.size() >= 5 ? piece_type_from_char(text[4]) : PieceType::None;

    MoveList legal;
    generate_legal(board_, legal);

    for (const Move move : legal) {
        if (move.from() != from || move.to() != to) continue;

        if (move.is_promotion()) {
            if (promotion != move.promotion_type()) continue;
        } else if (promotion != PieceType::None) {
            continue;
        }

        board_.make_move(move);
        history_.push_back(board_.key());
        return true;
    }

    return false;
}

void UCI::cmd_go(const Tokens& tokens) {
    TimeControl control;
    std::int64_t depth = 0;
    std::int64_t nodes = 0;
    bool is_ponder = false;

    for (std::size_t i = 1; i < tokens.size(); ++i) {
        const std::string& keyword = tokens[i];
        std::int64_t value = 0;

        // Every clock keyword is followed by exactly one number.
        const bool has_value =
            i + 1 < tokens.size() && parse_i64(tokens[i + 1], value) && value >= 0;

        if (keyword == "wtime" && has_value) {
            control.wtime = value;
            ++i;
        } else if (keyword == "btime" && has_value) {
            control.btime = value;
            ++i;
        } else if (keyword == "winc" && has_value) {
            control.winc = value;
            ++i;
        } else if (keyword == "binc" && has_value) {
            control.binc = value;
            ++i;
        } else if (keyword == "movestogo" && has_value) {
            control.movestogo = static_cast<int>(std::min<std::int64_t>(value, 1000));
            ++i;
        } else if (keyword == "movetime" && has_value) {
            control.movetime = value;
            ++i;
        } else if (keyword == "depth" && has_value) {
            depth = value;
            ++i;
        } else if (keyword == "nodes" && has_value) {
            nodes = value;
            ++i;
        } else if (keyword == "infinite") {
            control.infinite = true;
        } else if (keyword == "ponder") {
            is_ponder = true;
        }
        // Unsupported fields such as searchmoves and mate do not restrict the
        // search; ponder is handled above.
    }

    // Starting a search while one is running is a protocol error; replacing the
    // old one is the friendliest recovery.
    if (searching_.load(std::memory_order_acquire)) stop_and_wait();

    SearchLimits limits;
    limits.depth = static_cast<int>(std::min<std::int64_t>(depth, MAX_PLY - 2));
    limits.node_limit = static_cast<std::uint64_t>(nodes);
    limits.ponder = is_ponder;

    control.move_number = board_.fullmove_number();
    const TimeBudget budget = allocate_time(control, board_.side_to_move());
    limits.movetime_ms = budget.hard_ms;
    limits.soft_movetime_ms = budget.soft_ms;

    const bool no_explicit_limit = limits.depth == 0 && limits.node_limit == 0 &&
                                   control.movetime == 0;
    limits.infinite = control.infinite || (no_explicit_limit && budget.unlimited());

    if (!is_ponder && own_book_ && !opening_book_.empty()) {
        const Move book_move = opening_book_.weighted_choice(board_);
        if (book_move.is_ok()) {
            MoveList legal;
            generate_legal(board_, legal);
            if (std::find(legal.begin(), legal.end(), book_move) != legal.end()) {
                SearchResult book_result;
                book_result.best = book_move;
                print(bestmove_line(book_result));
                return;
            }
        }
    }

    start_search(limits);
}

void UCI::start_search(const SearchLimits& limits) {
    // A finished-but-unjoined thread must be reaped before its std::thread is
    // reassigned (assigning over a joinable thread calls std::terminate).
    wait();

    helper_threads_.clear();
    helper_searches_.clear();
    helper_boards_.clear();

    search_->set_thread_id(0);
    search_->set_game_history(history_);

    // A stale `stop` from the previous search must not kill this one.
    stop_flag_.store(false, std::memory_order_relaxed);
    search_->prepare_search(false);

    if (threads_ > MIN_THREADS) {
        try {
            const std::size_t helper_count = static_cast<std::size_t>(threads_ - 1);
            helper_boards_.reserve(helper_count);
            for (std::size_t i = 0; i < helper_count; ++i) {
                helper_boards_.push_back(board_);
            }

            helper_searches_.reserve(helper_count);
            for (std::size_t i = 0; i < helper_count; ++i) {
                auto helper =
                    std::make_unique<Search>(helper_boards_[i], tt_);
                helper->set_game_history(history_);
                helper->set_stop_flag(&stop_flag_);
                helper->set_thread_id(static_cast<int>(i + 1));
                helper->prepare_search(false);
                helper_searches_.push_back(std::move(helper));
            }
            helper_threads_.reserve(helper_count);
        } catch (const std::bad_alloc&) {
            helper_searches_.clear();
            helper_boards_.clear();
            helper_threads_.clear();
            print("info string failed to allocate helper search resources; using one thread");
        }
    }

    SearchLimits helper_limits = limits;
    helper_limits.movetime_ms = 0;
    helper_limits.soft_movetime_ms = 0;
    helper_limits.node_limit = 0;
    helper_limits.infinite = true;
    helper_limits.ponder = false;

    searching_.store(true, std::memory_order_release);

    try {
        thread_ = std::thread([this, limits, helper_limits]() {
            for (std::size_t i = 0; i < helper_searches_.size(); ++i) {
                Search* helper = helper_searches_[i].get();
                try {
                    helper_threads_.emplace_back([this, helper, helper_limits]() {
                        try {
                            helper->go(helper_limits);
                        } catch (const std::exception& error) {
                            print("info string helper search failed: " +
                                  std::string(error.what()));
                        }
                    });
                } catch (const std::system_error& error) {
                    print("info string could not start helper thread: " +
                          std::string(error.what()));
                    break;
                }
            }

            SearchResult result = search_->go(
                limits,
                [this](const SearchResult& info) {
                    SearchResult info_copy = info;
                    std::uint64_t total_nodes = search_->nodes();
                    for (const auto& helper : helper_searches_) {
                        total_nodes += helper->nodes();
                    }
                    info_copy.nodes = total_nodes;
                    print(info_line(info_copy));
                },
                [this](int depth, Move move, int move_number) {
                    print("info depth " + std::to_string(depth) + " currmove " + to_uci(move) +
                          " currmovenumber " + std::to_string(move_number));
                });

            stop_flag_.store(true, std::memory_order_release);
            for (std::thread& helper : helper_threads_) {
                if (helper.joinable()) helper.join();
            }

            result.nodes = search_->nodes();
            for (const auto& helper : helper_searches_) {
                result.nodes += helper->nodes();
            }
            print(bestmove_line(result));
            searching_.store(false, std::memory_order_release);
        });
    } catch (const std::system_error& error) {
        stop_flag_.store(true, std::memory_order_release);
        searching_.store(false, std::memory_order_release);
        print("info string could not start search thread: " + std::string(error.what()));
    }
}

void UCI::cmd_stop() {
    stop_flag_.store(true, std::memory_order_release);
    wait();
}

// ---------------------------------------------------------------------------
// Output formatting
// ---------------------------------------------------------------------------

std::string UCI::info_line(const SearchResult& result) const {
    std::ostringstream os;

    os << "info depth " << result.depth << " seldepth " << result.seldepth << " score ";

    if (is_mate_score(result.score)) {
        const int plies = SCORE_MATE - std::abs(result.score);
        const int moves = (plies + 1) / 2;
        os << "mate " << (result.score > 0 ? moves : -moves);
    } else {
        os << "cp " << result.score;
    }

    os << " nodes " << result.nodes << " nps " << static_cast<std::uint64_t>(result.nps())
       << " hashfull " << result.hashfull << " time "
       << static_cast<std::int64_t>(result.seconds * 1000.0);

    if (!result.pv.empty()) {
        os << " pv";
        for (const Move move : result.pv) os << ' ' << to_uci(move);
    }

    return os.str();
}

std::string UCI::bestmove_line(const SearchResult& result) const {
    std::string line = "bestmove " + (result.best.is_ok() ? to_uci(result.best) : "0000");
    if (ponder_ && result.best.is_ok() && result.pv.size() >= 2 && result.pv[1].is_ok()) {
        line += " ponder " + to_uci(result.pv[1]);
    }
    return line;
}

}  // namespace uc
