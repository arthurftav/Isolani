#include "board.hpp"
#include "eval.hpp"
#include "movegen.hpp"
#include "nnue.hpp"
#include "search.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

using namespace uc;

namespace {

int checks = 0;
int failures = 0;

void check(bool condition, const std::string& message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::printf("FAIL: %s\n", message.c_str());
    }
}

Move parse_move(const std::string& text) {
    const Square from = parse_square(std::string_view(text).substr(0, 2));
    const Square to = parse_square(std::string_view(text).substr(2, 2));
    if (text.size() >= 5) {
        return Move(from, to, MoveFlag::Promotion, piece_type_from_char(text[4]));
    }
    return Move(from, to);
}

bool play(Board& board, const std::string& text, Move& played) {
    const Move wanted = parse_move(text);
    MoveList legal;
    generate_legal(board, legal);
    for (const Move move : legal) {
        if (move.from() == wanted.from() && move.to() == wanted.to() &&
            (!wanted.is_promotion() || move.promotion_type() == wanted.promotion_type())) {
            board.make_move(move);
            played = move;
            return true;
        }
    }
    return false;
}

void check_accumulator(const Board& board, const std::string& context) {
    nnue::Accumulator refreshed{};
    nnue::refresh_accumulator(board, refreshed);
    check(board.current_accumulator() == refreshed, context);
}

void check_sequence(const std::string& fen, const std::vector<std::string>& moves,
                    const std::string& name) {
    Board board;
    check(board.set_fen(fen), name + ": FEN loads");
    check_accumulator(board, name + ": initial accumulator matches refresh");

    std::vector<Move> played;
    for (const std::string& text : moves) {
        Move move;
        const bool legal = play(board, text, move);
        check(legal, name + ": legal move " + text);
        if (!legal) break;
        played.push_back(move);
        check_accumulator(board, name + ": accumulator after " + text);
    }

    for (std::size_t i = played.size(); i-- > 0;) {
        board.unmake_move(played[i]);
        check_accumulator(board, name + ": accumulator after unmake");
    }
}

void check_network_loading() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        ("isolani_nnue_test_" + std::to_string(stamp) + ".nnue");
    nnue::Network file_network{};
    bool wrote_file = false;
    {
        std::ofstream output(path, std::ios::binary);
        if (output) {
            constexpr char magic[] = "ISOLANI_NNUE_V1";
            output.write(magic, static_cast<std::streamsize>(sizeof(magic) - 1));
            output.write(reinterpret_cast<const char*>(&file_network),
                         static_cast<std::streamsize>(sizeof(file_network)));
            wrote_file = static_cast<bool>(output);
        }
    }

    check(wrote_file, "network file: test fixture is written");
    if (wrote_file) {
        check(nnue::load_network(path.string()), "network file: valid header and payload load");
        check(nnue::is_loaded(), "network file: loaded state is set");

        {
            std::ofstream output(path, std::ios::binary | std::ios::trunc);
            output.write("BAD", 3);
        }
        check(!nnue::load_network(path.string()), "network file: invalid size is rejected");
        check(nnue::is_loaded(), "network file: failed load preserves the active network");

        {
            std::ofstream output(path, std::ios::binary | std::ios::trunc);
            constexpr char wrong_magic[] = "XXXXXXXXXXXXXXX";
            output.write(wrong_magic, static_cast<std::streamsize>(sizeof(wrong_magic) - 1));
            output.write(reinterpret_cast<const char*>(&file_network),
                         static_cast<std::streamsize>(sizeof(file_network)));
        }
        check(!nnue::load_network(path.string()), "network file: bad magic is rejected");
        check(nnue::is_loaded(), "network file: bad magic preserves the active network");
    }

    std::error_code error;
    std::filesystem::remove(path, error);
    check(!error, "network file: temporary fixture is removed");
    nnue::clear_network();
}

void check_score_bounds() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        ("isolani_nnue_bounds_" + std::to_string(stamp) + ".nnue");
    nnue::Network network{};
    nnue::Accumulator accumulator{};
    for (auto& perspective : accumulator.values) {
        std::fill(std::begin(perspective), std::end(perspective),
                  static_cast<std::int16_t>(nnue::QA));
    }

    auto write_network = [&]() {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        if (!output) return false;
        constexpr char magic[] = "ISOLANI_NNUE_V1";
        output.write(magic, static_cast<std::streamsize>(sizeof(magic) - 1));
        output.write(reinterpret_cast<const char*>(&network),
                     static_cast<std::streamsize>(sizeof(network)));
        return static_cast<bool>(output);
    };

    for (auto& group : network.output_weights) {
        std::fill(std::begin(group), std::end(group),
                  std::numeric_limits<std::int16_t>::max());
    }
    network.output_bias = std::numeric_limits<std::int32_t>::max();
    bool wrote = write_network();
    check(wrote, "score bounds: extreme positive network is written");
    if (wrote && nnue::load_network(path.string())) {
        const int score = nnue::evaluate_nnue(accumulator, Color::White);
        check(score == 30'000, "score bounds: positive output is capped, got " +
                                   std::to_string(score));
        check(!is_mate_score(score), "score bounds: positive evaluation is not classified as mate");
    } else {
        check(false, "score bounds: extreme positive network loads");
    }

    for (auto& group : network.output_weights) {
        std::fill(std::begin(group), std::end(group),
                  std::numeric_limits<std::int16_t>::min());
    }
    network.output_bias = std::numeric_limits<std::int32_t>::min();
    wrote = write_network();
    check(wrote, "score bounds: extreme negative network is written");
    if (wrote && nnue::load_network(path.string())) {
        const int score = nnue::evaluate_nnue(accumulator, Color::White);
        check(score == -30'000, "score bounds: negative output is capped, got " +
                                    std::to_string(score));
        check(!is_mate_score(score), "score bounds: negative evaluation is not classified as mate");
    } else {
        check(false, "score bounds: extreme negative network loads");
    }

    std::error_code error;
    std::filesystem::remove(path, error);
    check(!error, "score bounds: temporary fixture is removed");
    nnue::clear_network();
}

}  // namespace

int main() {
    check_network_loading();
    check_score_bounds();
    nnue::clear_network();
    Board delayed_load_board;
    check(delayed_load_board.set_fen("4k3/8/8/8/8/8/4P3/4K3 w - - 0 1"),
          "late load: FEN loads before the network");
    Move delayed_move;
    check(play(delayed_load_board, "e2e4", delayed_move),
          "late load: move before network loading");
    nnue::init_default_weights();
    nnue::set_enabled(true);
    check_accumulator(delayed_load_board,
                      "late load: accumulator refreshes after the network is loaded");
    delayed_load_board.unmake_move(delayed_move);
    check_accumulator(delayed_load_board,
                      "late load: older accumulator refreshes after unmake");

    nnue::Accumulator inference_input{};
    for (int perspective = 0; perspective < COLOR_NB; ++perspective) {
        for (int neuron = 0; neuron < nnue::HIDDEN_SIZE; ++neuron) {
            inference_input.values[perspective][neuron] =
                static_cast<std::int16_t>((perspective * 97 + neuron * 29) % 430 - 80);
        }
    }
    for (Color side : {Color::White, Color::Black}) {
        std::int64_t reference_sum = 0;
        for (int group = 0; group < COLOR_NB; ++group) {
            const Color perspective = group == 0 ? side : ~side;
            for (int neuron = 0; neuron < nnue::HIDDEN_SIZE; ++neuron) {
                const int activation =
                    std::clamp(static_cast<int>(
                                   inference_input.values[static_cast<int>(perspective)][neuron]),
                               0, nnue::QA);
                const int output_weight =
                    group == 0 ? (neuron * 3) % 7 - 3 : (neuron * 5 + 2) % 7 - 3;
                reference_sum += static_cast<std::int64_t>(activation) * activation *
                                 output_weight;
            }
        }
        const int expected =
            static_cast<int>((reference_sum / nnue::QA) * nnue::SCALE / (nnue::QA * nnue::QB));
        check(nnue::evaluate_nnue(inference_input, side) == expected,
              "inference: SCReLU result matches scalar reference");
    }

    check_sequence("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
                   {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "g8f6", "e1g1"},
                   "castling");
    check_sequence("4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1", {"e5d6"},
                   "en passant");
    check_sequence("4k3/8/8/3p4/4P3/8/8/4K3 w - - 0 1", {"e4d5"},
                   "capture");
    check_sequence("4k3/P7/8/8/8/8/8/4K3 w - - 0 1", {"a7a8q"},
                   "promotion");

    Board null_move_board;
    check(null_move_board.set_fen("4k3/8/8/8/8/8/8/4K3 w - - 0 1"),
          "null move: FEN loads");
    const nnue::Accumulator before_null = null_move_board.current_accumulator();
    null_move_board.make_null_move();
    check(null_move_board.current_accumulator() == before_null,
          "null move: accumulator remains unchanged");
    null_move_board.unmake_null_move();
    check_accumulator(null_move_board, "null move: accumulator after unmake");

    Board fallback_board;
    check(fallback_board.set_fen("4k3/8/8/8/8/8/8/4K3 w - - 0 1"),
          "fallback: FEN loads");
    nnue::set_enabled(false);
    const int classic_score = evaluate(fallback_board);
    nnue::clear_network();
    check(evaluate(fallback_board) == classic_score,
          "fallback: classic evaluation remains active without a network");
    nnue::set_enabled(true);

    if (failures != 0) {
        std::printf("%d/%d NNUE checks failed\n", failures, checks);
        return 1;
    }

    std::printf("ALL %d NNUE CHECKS PASSED\n", checks);
    return 0;
}
