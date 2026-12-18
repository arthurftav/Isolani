// ---------------------------------------------------------------------------
// Isolani - UCI protocol tests.
//
// These drive the real UCI class through complete sessions: handshake, option
// handling, `position` with move histories, `go` with every supported limit,
// `stop` during an infinite search, and blitz time controls.  The I/O is
// injected (string streams), so the tests exercise exactly the code path a GUI
// uses without spawning a process.
//
// The repetition test at the end is end-to-end: it asks the engine for its
// preferred move in a won position, builds a legal four-ply cycle that returns
// to the same position, feeds that cycle back through `position ... moves`, and
// checks that the search now refuses to repeat.
// ---------------------------------------------------------------------------

#include "board.hpp"
#include "movegen.hpp"
#include "timeman.hpp"
#include "types.hpp"
#include "uci.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <mutex>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace uc;

namespace {

int checks = 0;
int failures = 0;

void check(bool cond, const std::string& what) {
    ++checks;
    if (!cond) {
        ++failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

/// Last `bestmove X` payload in an output stream, empty when there is none.
std::string last_bestmove(const std::string& output) {
    std::string best;
    std::istringstream stream(output);
    std::string line;

    while (std::getline(stream, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.rfind("bestmove ", 0) == 0) best = line.substr(9);
    }

    return best;
}

/// Number of `bestmove` lines in an output stream.
int bestmove_count(const std::string& output) {
    int count = 0;
    std::istringstream stream(output);
    std::string line;

    while (std::getline(stream, line)) {
        if (line.rfind("bestmove ", 0) == 0) ++count;
    }

    return count;
}

bool has_positive_info_nodes_and_nps(const std::string& output) {
    std::istringstream lines(output);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.rfind("info ", 0) != 0) continue;

        std::istringstream fields(line);
        std::string field;
        std::uint64_t nodes = 0;
        std::uint64_t nps = 0;
        while (fields >> field) {
            if (field == "nodes") {
                fields >> nodes;
            } else if (field == "nps") {
                fields >> nps;
            }
        }
        if (nodes > 0 && nps > 0) return true;
    }
    return false;
}

Move parse_uci(const std::string& text) {
    if (text.size() < 4) return Move::none();

    const Square from = parse_square(std::string_view(text).substr(0, 2));
    const Square to = parse_square(std::string_view(text).substr(2, 2));
    if (from == Square::None || to == Square::None) return Move::none();

    if (text.size() >= 5) {
        return Move(from, to, MoveFlag::Promotion, piece_type_from_char(text[4]));
    }
    return Move(from, to);
}

bool is_legal_move(const Board& board, const std::string& text) {
    Board copy = board;
    MoveList legal;
    generate_legal(copy, legal);

    const Move wanted = parse_uci(text);
    if (!wanted.is_ok()) return false;

    for (const Move move : legal) {
        if (move.from() != wanted.from() || move.to() != wanted.to()) continue;
        if (move.is_promotion() != wanted.is_promotion()) continue;
        if (move.is_promotion() && move.promotion_type() != wanted.promotion_type()) continue;
        return true;
    }

    return false;
}

/// Runs a whole scripted session and returns everything the engine printed.
std::string session(const std::string& script) {
    std::istringstream in(script);
    std::ostringstream out;
    UCI uci(in, out);
    uci.run();
    return out.str();
}

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

constexpr const char* STARTPOS =
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

class SynchronizedBuffer final : public std::streambuf {
public:
    std::string str() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return data_;
    }

protected:
    std::streamsize xsputn(const char* text, std::streamsize count) override {
        std::lock_guard<std::mutex> lock(mutex_);
        data_.append(text, static_cast<std::size_t>(count));
        return count;
    }

    int_type overflow(int_type character) override {
        if (traits_type::eq_int_type(character, traits_type::eof())) {
            return traits_type::not_eof(character);
        }

        std::lock_guard<std::mutex> lock(mutex_);
        data_.push_back(traits_type::to_char_type(character));
        return character;
    }

private:
    mutable std::mutex mutex_;
    std::string data_;
};

}  // namespace

int main() {
    // --- handshake ----------------------------------------------------------
    {
        const std::string out = session("uci\nisready\nquit\n");

        check(contains(out, "id name Isolani 3.0"), "handshake: id name");
        check(contains(out, "id author "), "handshake: id author");
        check(contains(out, "option name Hash type spin default 128 min 1 max 2048"),
              "handshake: Hash option advertised");
        check(contains(out, "option name Threads type spin default 1 min 1 max 64"),
              "handshake: Threads option advertised");
        check(contains(out, "option name Ponder type check default false"),
              "handshake: Ponder option advertised");
        check(contains(out, "option name UseNNUE type check default true"),
              "handshake: UseNNUE option advertised");
        check(contains(out, "option name EvalFile type string default "),
              "handshake: EvalFile option advertised");
        check(contains(out, "uciok"), "handshake: uciok");
        check(contains(out, "readyok"), "handshake: isready answers readyok");

        const std::size_t uciok = out.find("uciok");
        const std::size_t readyok = out.find("readyok");
        check(uciok != std::string::npos && readyok != std::string::npos && uciok < readyok,
              "handshake: uciok comes before readyok");
    }

    // --- Threads option and resizing during search -------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("setoption name Threads value 4");
        check(uci.threads() == 4, "Threads option: sets four workers");
        uci.execute_line("setoption name Threads value 0");
        check(uci.threads() == 1, "Threads option: clamps zero to one worker");

        uci.execute_line("setoption name Threads value 4");
        uci.execute_line("position startpos");
        uci.execute_line("go infinite");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        check(uci.searching(), "Threads option: infinite search is running");

        uci.execute_line("setoption name Threads value 0");
        check(uci.threads() == 1, "Threads option: updates while stopping an active search");
        check(!uci.searching(), "Threads option: active search and helpers are joined");
        check(bestmove_count(out.str()) == 1,
              "Threads option: interrupted search emits exactly one bestmove");
    }

    // --- multi-threaded fixed-depth and timed searches ---------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);
        uci.execute_line("setoption name Threads value 4");
        uci.execute_line("position startpos");
        uci.execute_line("go depth 6");
        uci.wait();

        const std::string output = out.str();
        const std::string best = last_bestmove(output);
        check(bestmove_count(output) == 1, "Threads depth: exactly one bestmove");
        check(is_legal_move(uci.board(), best), "Threads depth: bestmove is legal");
        check(has_positive_info_nodes_and_nps(output),
              "Threads depth: info reports positive aggregate nodes and nps");
    }
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);
        uci.execute_line("setoption name Threads value 4");
        uci.execute_line("position startpos");
        uci.execute_line("go movetime 150");
        uci.wait();

        const std::string output = out.str();
        const std::string best = last_bestmove(output);
        check(bestmove_count(output) == 1, "Threads movetime: exactly one bestmove");
        check(is_legal_move(uci.board(), best), "Threads movetime: bestmove is legal");
        check(has_positive_info_nodes_and_nps(output),
              "Threads movetime: info reports positive aggregate nodes and nps");
    }

    // --- ponder option and bestmove ponder move ----------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("setoption name Ponder value true");
        uci.execute_line("position startpos");
        uci.execute_line("go depth 4");
        uci.wait();

        const std::string best = last_bestmove(out.str());
        std::istringstream fields(best);
        std::string best_move;
        std::string ponder_keyword;
        std::string ponder_move;
        fields >> best_move >> ponder_keyword >> ponder_move;
        check(ponder_keyword == "ponder" && parse_uci(best_move).is_ok() &&
                  parse_uci(ponder_move).is_ok(),
              "ponder option: bestmove includes a ponder move, got " + best);
    }

    // --- go ponder and ponderhit -------------------------------------------
    {
        std::istringstream in;
        SynchronizedBuffer buffer;
        std::ostream out(&buffer);
        UCI uci(in, out);

        uci.execute_line("position startpos");
        uci.execute_line("go ponder wtime 5000 btime 5000");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        check(bestmove_count(buffer.str()) == 0,
              "ponder: no bestmove is emitted before ponderhit");
        check(uci.searching(), "ponder: search remains active before ponderhit");

        const auto start = std::chrono::steady_clock::now();
        uci.execute_line("ponderhit");
        uci.wait();

        check(seconds_since(start) < 1.0, "ponderhit: search finishes promptly");
        check(!last_bestmove(buffer.str()).empty(), "ponderhit: bestmove is emitted");
    }

    // --- stop during ponder ------------------------------------------------
    {
        std::istringstream in;
        SynchronizedBuffer buffer;
        std::ostream out(&buffer);
        UCI uci(in, out);

        uci.execute_line("position startpos");
        uci.execute_line("go ponder wtime 5000 btime 5000");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        check(bestmove_count(buffer.str()) == 0, "ponder stop: no premature bestmove");

        const auto start = std::chrono::steady_clock::now();
        uci.execute_line("stop");
        check(seconds_since(start) < 1.0, "ponder stop: stop is responsive");
        check(!last_bestmove(buffer.str()).empty(), "ponder stop: bestmove is emitted");
    }

    // --- setoption UseNNUE --------------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("setoption name UseNNUE value false");
        check(!nnue::is_enabled(), "setoption: UseNNUE can be disabled");
        uci.execute_line("setoption name UseNNUE value true");
        check(nnue::is_enabled(), "setoption: UseNNUE can be enabled");
    }

    // --- setoption Hash -----------------------------------------------------
    {
        std::istringstream in("setoption name Hash value 128\nisready\nquit\n");
        std::ostringstream out;
        UCI uci(in, out);
        uci.run();

        check(uci.hash_mb() == 128, "setoption: Hash resized to 128 MB, got " +
                                        std::to_string(uci.hash_mb()));
        check(contains(out.str(), "readyok"), "setoption: engine still answers after resize");
    }
    {
        std::istringstream in("setoption name Hash value 0\nquit\n");
        std::ostringstream out;
        UCI uci(in, out);
        uci.run();

        check(uci.hash_mb() == 1, "setoption: Hash 0 is clamped to 1 MB");
    }
    {
        std::istringstream in("setoption name Hash value nonsense\nquit\n");
        std::ostringstream out;
        UCI uci(in, out);
        uci.run();

        check(uci.hash_mb() == 128, "setoption: malformed Hash value is ignored");
    }
    {
        // Resizing during a search must stop the search cleanly first.
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("position startpos");
        uci.execute_line("go infinite");
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        check(uci.searching(), "setoption: infinite search is running");

        uci.execute_line("setoption name Hash value 8");
        check(!uci.searching(), "setoption: resizing stopped the search");
        check(uci.hash_mb() == 8, "setoption: Hash resized during a session");
        check(contains(out.str(), "bestmove "), "setoption: interrupted search printed bestmove");
    }

    // --- position -----------------------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        check(uci.board().get_fen() == STARTPOS, "position: starts from the start position");

        uci.execute_line("position startpos moves e2e4 e7e5 g1f3");
        check(uci.board().get_fen() ==
                  "rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2",
              "position: startpos moves applied, got " + uci.board().get_fen());
        check(uci.game_history().size() == 3, "position: three keys recorded for three moves");

        Board initial;
        check(initial.set_fen(STARTPOS), "position: parse startpos for the key check");
        check(!uci.game_history().empty() && uci.game_history().front() == initial.key(),
              "position: history starts with the initial position key");

        // Castling and promotions go through the same path.
        uci.execute_line("position fen r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1 moves e1g1");
        check(uci.board().get_fen() == "r3k2r/8/8/8/8/8/8/R4RK1 b kq - 1 1",
              "position: castling applied, got " + uci.board().get_fen());

        uci.execute_line("position fen 8/P7/8/8/8/8/8/k6K w - - 0 1 moves a7a8q");
        check(uci.board().get_fen() == "Q7/8/8/8/8/8/8/k6K b - - 0 1",
              "position: promotion applied, got " + uci.board().get_fen());

        // An illegal move is rejected without corrupting the position.
        uci.execute_line("position startpos moves e2e5");
        check(uci.board().get_fen() == STARTPOS, "position: illegal move leaves the board alone");
        check(uci.game_history().empty(), "position: illegal move records no history");

        // A fresh `position startpos` clears the previous history.
        uci.execute_line("position startpos");
        check(uci.game_history().empty(), "position: startpos clears history");
    }

    // --- game history: a real four-ply cycle --------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("position startpos moves g1f3 g8f6 f3g1 f6g8");

        check(uci.game_history().size() == 4, "history: four preceding positions recorded");
        check(uci.board().key() == uci.game_history().front(),
              "history: the cycle returned to the start key");
        check(uci.game_history().size() == 4 && uci.game_history()[1] != uci.game_history()[3],
              "history: the intermediate positions differ");
    }

    // --- iterative deepening output ----------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("position startpos");
        uci.execute_line("go depth 4");
        uci.wait();

        const std::string text = out.str();
        check(contains(text, "info depth 1 "), "go depth: first iteration reported");
        check(contains(text, "info depth 4 "), "go depth: last iteration reported");
        check(contains(text, "seldepth"), "go depth: seldepth reported");
        check(contains(text, "score cp "), "go depth: cp score reported");
        check(contains(text, "nodes "), "go depth: nodes reported");
        check(contains(text, "nps "), "go depth: nps reported");
        check(contains(text, "hashfull "), "go depth: hashfull reported");
        check(contains(text, "time "), "go depth: time reported");
        check(contains(text, " pv "), "go depth: pv reported");

        const std::string best = last_bestmove(text);
        check(!best.empty(), "go depth: bestmove printed");
        check(bestmove_count(text) == 1, "go depth: exactly one bestmove");
        check(is_legal_move(uci.board(), best),
              "go depth: bestmove " + best + " is legal in the position");
    }

    // --- mate score in info -------------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line(
            "position fen rnbqkbnr/pppp1ppp/8/4p3/2B1P3/5Q2/PPPP1PPP/RNB1K1NR w KQkq - 0 3");
        uci.execute_line("go depth 3");
        uci.wait();

        check(contains(out.str(), "score mate 1"), "mate: info reports mate 1");
        check(last_bestmove(out.str()) == "f3f7", "mate: plays Qxf7#, got " +
                                                      last_bestmove(out.str()));
    }

    // --- no legal move ------------------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("position fen 7k/5Q2/6K1/8/8/8/8/8 b - - 0 1");
        uci.execute_line("go depth 3");
        uci.wait();

        check(last_bestmove(out.str()) == "0000", "stalemate: bestmove 0000, got " +
                                                      last_bestmove(out.str()));
    }

    // --- go infinite + stop -------------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("position startpos");
        uci.execute_line("go infinite");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));

        check(uci.searching(), "infinite: search keeps running");
        check(contains(out.str(), "info depth 1 "), "infinite: reports iterations while running");

        const auto start = std::chrono::steady_clock::now();
        uci.execute_line("stop");
        const double elapsed = seconds_since(start);

        check(!uci.searching(), "infinite: stop ended the search");
        check(elapsed < 1.0, "infinite: stop was responsive, took " +
                                 std::to_string(elapsed) + " s");
        check(contains(out.str(), "bestmove "), "infinite: stop printed bestmove");
    }

    // --- isready while searching -------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("position startpos");
        uci.execute_line("go infinite");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        const auto start = std::chrono::steady_clock::now();
        uci.execute_line("isready");
        const double elapsed = seconds_since(start);

        check(elapsed < 0.5, "isready: answered immediately during a search");
        check(uci.searching(), "isready: did not stop the search");
        check(contains(out.str(), "readyok"), "isready: readyok during search");

        uci.execute_line("stop");
        check(!uci.searching(), "isready: stop still works afterwards");
    }

    // --- quit during an infinite search ------------------------------------
    {
        const auto start = std::chrono::steady_clock::now();
        const std::string out = session("position startpos\ngo infinite\nquit\n");
        const double elapsed = seconds_since(start);

        check(elapsed < 2.0, "quit: session ended promptly, took " + std::to_string(elapsed) + " s");
        check(contains(out, "bestmove "), "quit: bestmove printed before exiting");
    }

    // --- go movetime --------------------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("position startpos");
        const auto start = std::chrono::steady_clock::now();
        uci.execute_line("go movetime 100");
        uci.wait();
        const double elapsed = seconds_since(start);

        check(elapsed >= 0.02, "movetime: actually thought, took " + std::to_string(elapsed) + " s");
        check(elapsed < 1.0, "movetime: respected the budget, took " + std::to_string(elapsed) + " s");
        check(!last_bestmove(out.str()).empty(), "movetime: bestmove printed");
    }

    // --- currmove after 1000 ms --------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line(
            "position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1");
        uci.execute_line("go movetime 1350");
        uci.wait();

        const std::string text = out.str();
        check(contains(text, " currmove "), "currmove: emitted after 1000 ms");
        check(contains(text, " currmovenumber "), "currmove: currmovenumber emitted after 1000 ms");
    }

    // --- go nodes -----------------------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("position startpos");
        uci.execute_line("go nodes 5000");
        uci.wait();

        check(!last_bestmove(out.str()).empty(), "nodes: bestmove printed");
        check(!contains(out.str(), "info depth 20 "), "nodes: stopped long before depth 20");
    }

    // --- blitz time control -------------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("position startpos");
        const auto start = std::chrono::steady_clock::now();
        uci.execute_line("go wtime 1000 btime 1000 winc 100 binc 100");
        uci.wait();
        const double elapsed = seconds_since(start);

        check(elapsed >= 0.02, "blitz: thought for a moment, took " + std::to_string(elapsed) + " s");
        check(elapsed < 2.0, "blitz: did not burn the clock, took " + std::to_string(elapsed) + " s");
        check(!last_bestmove(out.str()).empty(), "blitz: bestmove printed");
        check(is_legal_move(uci.board(), last_bestmove(out.str())), "blitz: bestmove is legal");
    }

    // --- movestogo ----------------------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        uci.execute_line("position startpos");
        const auto start = std::chrono::steady_clock::now();
        uci.execute_line("go wtime 2000 btime 2000 movestogo 20");
        uci.wait();
        const double elapsed = seconds_since(start);

        check(elapsed < 2.0, "movestogo: respected the clock, took " + std::to_string(elapsed) + " s");
        check(!last_bestmove(out.str()).empty(), "movestogo: bestmove printed");
    }

    // --- ucinewgame ---------------------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        check(uci.hashfull() == 0, "ucinewgame: table starts empty");

        uci.execute_line("setoption name Hash value 4");
        uci.execute_line("position startpos");
        uci.execute_line("go depth 7");
        uci.wait();
        check(uci.hashfull() > 0, "ucinewgame: search filled the table");

        uci.execute_line("ucinewgame");
        check(uci.hashfull() == 0, "ucinewgame: table cleared");
        check(uci.game_history().empty(), "ucinewgame: history cleared");
    }

    // --- debug / unknown commands ------------------------------------------
    {
        std::istringstream in;
        std::ostringstream out;
        UCI uci(in, out);

        check(uci.execute_line("debug on"), "debug: accepted");
        check(uci.execute_line("register later"), "register: accepted");
        check(uci.execute_line("ponderhit"), "ponderhit: accepted");
        check(uci.execute_line("nonsense"), "unknown: does not end the session");
        check(contains(out.str(), "unknown command"), "unknown: reported as info string");
    }

    // --- repetition: the engine must not walk into a known position ---------
    {
        constexpr const char* FEN = "4k3/8/8/8/8/8/8/3QK3 w - - 10 20";

        Board root;
        check(root.set_fen(FEN), "repetition: parse root");

        // What does the engine like without any history?
        std::istringstream in_a;
        std::ostringstream out_a;
        UCI first(in_a, out_a);
        first.execute_line(std::string("position fen ") + FEN);
        first.execute_line("go depth 4");
        first.wait();

        const std::string x_text = last_bestmove(out_a.str());
        check(is_legal_move(root, x_text), "repetition: baseline bestmove is legal: " + x_text);

        const Move x = parse_uci(x_text);

        // Build X, y, reverse(X), reverse(y): a legal cycle back to the root.
        Board cycle = root;
        cycle.make_move(x);

        MoveList replies;
        generate_legal(cycle, replies);

        const Move reverse_x(x.to(), x.from());
        Move chosen_y = Move::none();
        Move reverse_y = Move::none();

        for (const Move y : replies) {
            cycle.make_move(y);

            MoveList after_y;
            generate_legal(cycle, after_y);
            if (std::find(after_y.begin(), after_y.end(), reverse_x) == after_y.end()) {
                cycle.unmake_move(y);
                continue;
            }

            cycle.make_move(reverse_x);

            MoveList after_rx;
            generate_legal(cycle, after_rx);
            const Move ry(y.to(), y.from());
            const bool ry_ok = std::find(after_rx.begin(), after_rx.end(), ry) != after_rx.end();

            cycle.unmake_move(reverse_x);

            if (ry_ok) {
                chosen_y = y;
                reverse_y = ry;
                cycle.unmake_move(y);
                break;
            }

            cycle.unmake_move(y);
        }

        check(chosen_y.is_ok(), "repetition: found a reversible reply");
        check(reverse_y.is_ok(), "repetition: found a reversible return");

        if (chosen_y.is_ok() && reverse_y.is_ok()) {
            const std::string moves = x_text + " " + to_uci(chosen_y) + " " + to_uci(reverse_x) +
                                      " " + to_uci(reverse_y);

            std::istringstream in_b;
            std::ostringstream out_b;
            UCI second(in_b, out_b);

            second.execute_line(std::string("position fen ") + FEN + " moves " + moves);
            check(second.board().key() == root.key(), "repetition: position rebuilt the cycle");
            check(second.game_history().size() == 4, "repetition: four keys in the history");

            second.execute_line("go depth 4");
            second.wait();

            const std::string y_text = last_bestmove(out_b.str());
            check(!y_text.empty() && y_text != "0000", "repetition: a move is still returned");
            check(y_text != x_text,
                  "repetition: avoids the repeating move " + x_text + ", played " + y_text);
            check(is_legal_move(second.board(), y_text), "repetition: alternative is legal");
        }
    }

    // --- time manager, pure function ---------------------------------------
    {
        TimeControl tc;
        tc.wtime = 60'000;
        tc.btime = 60'000;

        const TimeBudget even = allocate_time(tc, Color::White);
        check(even.soft_ms == 1997, "timeman: sudden death soft budget, got " +
                                        std::to_string(even.soft_ms));
        check(even.hard_ms == 5991, "timeman: sudden death hard budget, got " +
                                        std::to_string(even.hard_ms));

        TimeControl with_moves = tc;
        with_moves.movestogo = 10;
        const TimeBudget ten = allocate_time(with_moves, Color::White);
        check(ten.soft_ms == 59920 / 11,
              "timeman: movestogo 10 uses the period horizon, got " +
                  std::to_string(ten.soft_ms));
        check(ten.hard_ms == ten.soft_ms * 2,
              "timeman: movestogo 10 allows a doubled soft budget");

        TimeControl increment = tc;
        increment.winc = 1000;
        const TimeBudget inc = allocate_time(increment, Color::White);
        check(inc.soft_ms == 2396 && inc.soft_ms > even.soft_ms,
              "timeman: increment raises the soft budget (capped at 1/25), got " +
                  std::to_string(inc.soft_ms));

        TimeControl fixed;
        fixed.movetime = 1000;
        const TimeBudget exact = allocate_time(fixed, Color::White);
        check(exact.soft_ms == 920 && exact.hard_ms == 920,
              "timeman: movetime subtracts the overhead");

        TimeControl tiny_overhead;
        tiny_overhead.movetime = 500;
        const TimeBudget clamped = allocate_time(tiny_overhead, Color::White, 1000);
        check(clamped.soft_ms == 1 && clamped.hard_ms == 1,
              "timeman: never returns a zero or negative budget");

        TimeControl low;
        low.wtime = 50;
        low.btime = 50;
        const TimeBudget scramble = allocate_time(low, Color::White);
        check(scramble.soft_ms >= 1 && scramble.hard_ms >= scramble.soft_ms &&
                  scramble.hard_ms <= 20,
              "timeman: low clock keeps the budget small");

        TimeControl black_clock;
        black_clock.wtime = 1000;
        black_clock.btime = 60'000;
        const TimeBudget black = allocate_time(black_clock, Color::Black);
        check(black.soft_ms == 1997, "timeman: Black uses btime, got " +
                                         std::to_string(black.soft_ms));

        TimeControl infinite;
        infinite.infinite = true;
        check(allocate_time(infinite, Color::White).unlimited(),
              "timeman: infinite means no budget");

        TimeControl no_clock;
        check(allocate_time(no_clock, Color::White).unlimited(),
              "timeman: no clock and no movetime means no budget");

        // Opening vs middlegame calibration (5+0 game: 300s on clock).
        TimeControl opening_5m;
        opening_5m.wtime = 300'000;
        opening_5m.btime = 300'000;
        opening_5m.move_number = 2;
        const TimeBudget open_b = allocate_time(opening_5m, Color::White);
        check(open_b.soft_ms <= 3000,
              "timeman: opening move 2 soft <= 3s in 5+0, got " + std::to_string(open_b.soft_ms));
        check(open_b.hard_ms <= 6000,
              "timeman: opening move 2 hard <= 6s in 5+0, got " + std::to_string(open_b.hard_ms));

        TimeControl middle_5m = opening_5m;
        middle_5m.move_number = 16;
        const TimeBudget mid_b = allocate_time(middle_5m, Color::White);
        check(mid_b.soft_ms > open_b.soft_ms * 2,
              "timeman: middlegame invests significantly more time than move 2");

        // 40/600+1 uses the known period length rather than sudden-death sharing.
        TimeControl banksia_40_600;
        banksia_40_600.wtime = 600'000;
        banksia_40_600.btime = 600'000;
        banksia_40_600.winc = 1'000;
        banksia_40_600.binc = 1'000;
        banksia_40_600.movestogo = 40;
        banksia_40_600.move_number = 1;
        const TimeBudget b_open = allocate_time(banksia_40_600, Color::White);
        check(b_open.soft_ms >= 14'000 && b_open.soft_ms <= 16'000,
              "timeman: 40/600+1 allocates roughly 15 seconds, got " +
                  std::to_string(b_open.soft_ms));
        check(b_open.soft_ms == 599920 / 41 + 750,
              "timeman: movestogo allocation includes 75% of the increment");
        check(b_open.hard_ms == b_open.soft_ms * 2,
              "timeman: 40/600+1 hard budget permits twice the soft budget");

        TimeControl final_move;
        final_move.wtime = 5'000;
        final_move.btime = 5'000;
        final_move.movestogo = 1;
        const TimeBudget last = allocate_time(final_move, Color::White);
        check(last.soft_ms >= 3'000 && last.soft_ms <= 4'000,
              "timeman: final-period move uses most of safe time, got " +
                  std::to_string(last.soft_ms));
        check(last.hard_ms > last.soft_ms && last.hard_ms < 5'000,
              "timeman: final-period hard budget leaves a safety reserve, got " +
                  std::to_string(last.hard_ms));

        TimeControl sudden_death = tc;
        sudden_death.movestogo = 0;
        const TimeBudget sudden = allocate_time(sudden_death, Color::White);
        check(sudden.soft_ms == even.soft_ms && sudden.hard_ms == even.hard_ms,
              "timeman: movestogo 0 preserves sudden-death allocation");

        // Fast sudden-death clocks need a conservative one-move ceiling.
        TimeControl fast_blitz;
        fast_blitz.wtime = 15'000;
        fast_blitz.btime = 15'000;
        fast_blitz.winc = 100;
        fast_blitz.binc = 100;
        const TimeBudget fast = allocate_time(fast_blitz, Color::White);
        const std::int64_t fast_usable = fast_blitz.wtime - DEFAULT_MOVE_OVERHEAD_MS;
        check(fast.hard_ms <= fast_usable / 4,
              "timeman: fast blitz hard budget stays within 25% of usable time");
        check(fast.soft_ms <= 600,
              "timeman: fast blitz soft budget stays conservative");

        // These legacy controls isolate allocation behavior from the increased
        // default overhead.
        TimeControl legacy_final;
        legacy_final.wtime = 600'000;
        legacy_final.btime = 600'000;
        legacy_final.winc = 1'000;
        legacy_final.binc = 1'000;
        legacy_final.movestogo = 1;
        const TimeBudget legacy_last =
            allocate_time(legacy_final, Color::White, 30);
        check(legacy_last.soft_ms == 449'888 &&
                  legacy_last.hard_ms == 539'865,
              "timeman: 40/600+1 movestogo 1 allocation remains unchanged");

        TimeControl legacy_sudden;
        legacy_sudden.wtime = 300'000;
        legacy_sudden.btime = 300'000;
        const TimeBudget legacy_long =
            allocate_time(legacy_sudden, Color::White, 30);
        check(legacy_long.soft_ms == 6'249 && legacy_long.hard_ms == 18'747,
              "timeman: 300s sudden-death allocation remains unchanged");
    }

    if (failures == 0) {
        std::printf("ALL %d UCI CHECKS PASSED\n", checks);
        return 0;
    }

    std::printf("%d / %d UCI CHECKS FAILED\n", failures, checks);
    return 1;
}
