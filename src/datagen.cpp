#include "datagen.hpp"

#include "board.hpp"
#include "movegen.hpp"
#include "search.hpp"
#include "tt.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <limits>
#include <mutex>
#include <random>
#include <system_error>
#include <thread>
#include <vector>

namespace uc {
namespace {

constexpr const char* STARTPOS_FEN =
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
constexpr int RANDOM_OPENING_PLIES = 8;
constexpr int MIN_RECORD_PLY = 16;
constexpr int MAX_GAME_PLIES = 400;
constexpr int ADJUDICATION_SCORE = 1000;
constexpr int ADJUDICATION_PLIES = 4;

bool is_bare_kings(const Board& board) noexcept {
    return board.occupancy() == board.pieces(PieceType::King);
}

void report_progress(std::uint64_t completed_games, std::uint64_t total_games,
                     std::uint64_t positions, std::uint64_t white_wins,
                     std::uint64_t draws, std::uint64_t black_wins,
                     double elapsed_seconds, bool newline) {
    const double positions_per_second =
        elapsed_seconds > 0.0 ? static_cast<double>(positions) / elapsed_seconds : 0.0;
    std::printf("\rDatagen: %llu/%llu games | %llu positions | %.1f positions/s | W/D/L %llu/%llu/%llu%s",
                static_cast<unsigned long long>(completed_games),
                static_cast<unsigned long long>(total_games),
                static_cast<unsigned long long>(positions), positions_per_second,
                static_cast<unsigned long long>(white_wins),
                static_cast<unsigned long long>(draws),
                static_cast<unsigned long long>(black_wins), newline ? "\n" : "");
    std::fflush(stdout);
}

}  // namespace

BulletEntry encode_bullet_entry(const Board& board, int score,
                                std::uint8_t result) noexcept {
    BulletEntry entry{};
    const Color stm = board.side_to_move();
    const bool mirror = stm == Color::Black;

    Bitboard source_occupancy = board.occupancy();
    while (source_occupancy != BB_EMPTY) {
        const Square source_square = pop_lsb(source_occupancy);
        const int square = static_cast<int>(source_square) ^ (mirror ? 56 : 0);
        entry.occ |= square_bb(static_cast<Square>(square));
    }

    Bitboard encoded_squares = entry.occ;
    std::size_t piece_index = 0;
    while (encoded_squares != BB_EMPTY) {
        const Square encoded_square = pop_lsb(encoded_squares);
        const int source_index =
            static_cast<int>(encoded_square) ^ (mirror ? 56 : 0);
        const Piece piece = board.piece_on(static_cast<Square>(source_index));
        const std::uint8_t type =
            static_cast<std::uint8_t>(static_cast<int>(type_of(piece)) - 1);
        const std::uint8_t color = color_of(piece) == stm ? 0 : 8;
        const std::uint8_t nibble = static_cast<std::uint8_t>(color | type);
        entry.pcs[piece_index / 2] |=
            static_cast<std::uint8_t>(nibble << (4 * (piece_index % 2)));
        ++piece_index;
    }

    const Square stm_king = board.king_square(stm);
    const Square opponent_king = board.king_square(~stm);
    entry.ksq = static_cast<std::uint8_t>(static_cast<int>(stm_king) ^ (mirror ? 56 : 0));
    entry.opp_ksq =
        static_cast<std::uint8_t>(static_cast<int>(opponent_king) ^ (mirror ? 56 : 0));
    entry.score = static_cast<std::int16_t>(std::clamp(
        score, static_cast<int>(std::numeric_limits<std::int16_t>::min()),
        static_cast<int>(std::numeric_limits<std::int16_t>::max())));
    entry.result = result;
    return entry;
}

bool run_datagen(std::uint64_t games, std::uint64_t nodes_per_move,
                 const std::string& output_file, unsigned threads) {
    if (games == 0 || nodes_per_move == 0 || threads == 0 || output_file.empty()) {
        std::fprintf(stderr, "error: datagen requires positive games, nodes, threads, and an output path\n");
        return false;
    }

    std::ofstream output(output_file, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::fprintf(stderr, "error: could not open datagen output file '%s'\n", output_file.c_str());
        return false;
    }

    const unsigned worker_count = static_cast<unsigned>(
        std::min<std::uint64_t>(games, static_cast<std::uint64_t>(threads)));
    std::atomic<std::uint64_t> next_game{0};
    std::atomic<std::uint64_t> completed_games{0};
    std::atomic<std::uint64_t> total_positions{0};
    std::atomic<std::uint64_t> white_wins{0};
    std::atomic<std::uint64_t> draws{0};
    std::atomic<std::uint64_t> black_wins{0};
    std::atomic<bool> failed{false};
    std::mutex output_mutex;
    std::mutex error_mutex;
    std::string failure_message;

    const auto fail = [&](const std::string& message) {
        bool expected = false;
        if (failed.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
            std::lock_guard<std::mutex> lock(error_mutex);
            failure_message = message;
        }
    };

    const auto seed_base = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const auto start_time = std::chrono::steady_clock::now();

    const auto worker = [&](unsigned worker_index) {
        try {
            Board board;
            TranspositionTable tt(16);
            Search search(board, tt);
            std::mt19937_64 rng(seed_base + worker_index);

            while (!failed.load(std::memory_order_acquire)) {
                const std::uint64_t game_id = next_game.fetch_add(1, std::memory_order_relaxed);
                if (game_id >= games) break;

                std::vector<BulletEntry> entries;
                std::vector<Color> sides_to_move;
                std::uint8_t white_result = 1;
                bool game_finished = false;
                bool opening_ready = false;

                while (!opening_ready && !failed.load(std::memory_order_acquire)) {
                    if (!board.set_fen(STARTPOS_FEN)) {
                        fail("failed to initialize the start position");
                        break;
                    }
                    tt.clear();
                    search.clear_game_history();
                    std::vector<std::uint64_t> history{board.key()};
                    bool discard_game = false;

                    for (int opening_ply = 0; opening_ply < RANDOM_OPENING_PLIES; ++opening_ply) {
                        MoveList legal;
                        generate_legal(board, legal);
                        if (legal.empty()) {
                            discard_game = true;
                            break;
                        }

                        std::uniform_int_distribution<std::size_t> choose_move(0, legal.size() - 1);
                        board.make_move(legal[choose_move(rng)]);
                        history.push_back(board.key());
                    }

                    if (!discard_game) {
                        opening_ready = true;
                        Color advantaged_side = Color::None;
                        int advantage_streak = 0;
                        while (!game_finished && !failed.load(std::memory_order_acquire)) {
                            MoveList legal;
                            generate_legal(board, legal);
                            if (legal.empty()) {
                                white_result = board.in_check()
                                                   ? (board.side_to_move() == Color::White ? 0 : 2)
                                                   : 1;
                                game_finished = true;
                                break;
                            }

                            if (is_repetition(history, board.halfmove_clock()) ||
                                board.halfmove_clock() >= 100 || is_bare_kings(board)) {
                                white_result = 1;
                                game_finished = true;
                                break;
                            }

                            const int ply = static_cast<int>(history.size()) - 1;
                            if (ply >= MAX_GAME_PLIES) {
                                white_result = 1;
                                game_finished = true;
                                break;
                            }

                            std::vector<std::uint64_t> previous_positions(history.begin(),
                                                                          history.end() - 1);
                            search.set_game_history(previous_positions);
                            SearchLimits limits;
                            limits.depth = MAX_PLY - 2;
                            limits.node_limit = nodes_per_move;
                            const SearchResult search_result = search.go(limits);

                            if (!search_result.best.is_ok() ||
                                std::find(legal.begin(), legal.end(), search_result.best) ==
                                    legal.end()) {
                                fail("search returned no legal move during self-play");
                                break;
                            }

                            if (std::abs(search_result.score) >= ADJUDICATION_SCORE) {
                                const Color current_advantage =
                                    search_result.score > 0 ? board.side_to_move()
                                                            : ~board.side_to_move();
                                if (current_advantage == advantaged_side) {
                                    ++advantage_streak;
                                } else {
                                    advantaged_side = current_advantage;
                                    advantage_streak = 1;
                                }
                                if (advantage_streak >= ADJUDICATION_PLIES) {
                                    white_result =
                                        advantaged_side == Color::White ? 2 : 0;
                                    game_finished = true;
                                }
                            } else {
                                advantaged_side = Color::None;
                                advantage_streak = 0;
                            }

                            const Move best = search_result.best;
                            const bool is_quiet =
                                !best.is_promotion() && !best.is_en_passant() &&
                                board.piece_on(best.to()) == Piece::None;
                            if (ply >= MIN_RECORD_PLY && !board.in_check() &&
                                std::abs(search_result.score) <= 10000 && is_quiet) {
                                entries.push_back(
                                    encode_bullet_entry(board, search_result.score, 0));
                                sides_to_move.push_back(board.side_to_move());
                            }

                            board.make_move(best);
                            history.push_back(board.key());
                        }
                    }

                    if (failed.load(std::memory_order_acquire)) break;
                }

                if (failed.load(std::memory_order_acquire)) break;

                for (std::size_t i = 0; i < entries.size(); ++i) {
                    entries[i].result = sides_to_move[i] == Color::White
                                            ? white_result
                                            : static_cast<std::uint8_t>(2 - white_result);
                }

                {
                    std::lock_guard<std::mutex> lock(output_mutex);
                    if (!entries.empty()) {
                        output.write(reinterpret_cast<const char*>(entries.data()),
                                     static_cast<std::streamsize>(entries.size() *
                                                                  sizeof(BulletEntry)));
                        output.flush();
                    }
                    if (!output) {
                        fail("failed while writing the datagen output file");
                        break;
                    }
                }

                total_positions.fetch_add(entries.size(), std::memory_order_relaxed);
                if (white_result == 2) {
                    white_wins.fetch_add(1, std::memory_order_relaxed);
                } else if (white_result == 1) {
                    draws.fetch_add(1, std::memory_order_relaxed);
                } else {
                    black_wins.fetch_add(1, std::memory_order_relaxed);
                }
                completed_games.fetch_add(1, std::memory_order_release);
            }
        } catch (const std::exception& error) {
            fail(std::string("datagen worker failed: ") + error.what());
        }
    };

    std::vector<std::thread> workers;
    workers.reserve(worker_count);
    try {
        for (unsigned i = 0; i < worker_count; ++i) workers.emplace_back(worker, i);
    } catch (const std::system_error& error) {
        fail(std::string("could not start datagen worker: ") + error.what());
    }

    auto last_progress = start_time;
    while (completed_games.load(std::memory_order_acquire) < games &&
           !failed.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        const auto now = std::chrono::steady_clock::now();
        if (now - last_progress >= std::chrono::seconds(2)) {
            const double elapsed = std::chrono::duration<double>(now - start_time).count();
            report_progress(completed_games.load(std::memory_order_relaxed), games,
                            total_positions.load(std::memory_order_relaxed),
                            white_wins.load(std::memory_order_relaxed),
                            draws.load(std::memory_order_relaxed),
                            black_wins.load(std::memory_order_relaxed), elapsed, false);
            last_progress = now;
        }
    }

    for (std::thread& thread : workers) {
        if (thread.joinable()) thread.join();
    }

    output.flush();
    if (!output && !failed.load(std::memory_order_acquire)) {
        fail("failed to flush the datagen output file");
    }

    const auto end_time = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(end_time - start_time).count();
    report_progress(completed_games.load(std::memory_order_relaxed), games,
                    total_positions.load(std::memory_order_relaxed),
                    white_wins.load(std::memory_order_relaxed),
                    draws.load(std::memory_order_relaxed),
                    black_wins.load(std::memory_order_relaxed), elapsed, true);

    if (failed.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(error_mutex);
        std::fprintf(stderr, "error: %s\n", failure_message.c_str());
        return false;
    }
    return completed_games.load(std::memory_order_acquire) == games;
}

}  // namespace uc
