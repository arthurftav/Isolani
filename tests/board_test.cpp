// Ultrachess - board representation tests (FEN, make/unmake, attacks, state stack).
#include "board.hpp"
#include "movegen.hpp"
#include "types.hpp"
#include "zobrist.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <random>
#include <string>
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

void check_eq(const std::string& got, const std::string& want, const std::string& what) {
    ++checks;
    if (got != want) {
        ++failures;
        std::printf("FAIL: %s\n   got:  %s\n   want: %s\n", what.c_str(), got.c_str(),
                    want.c_str());
    }
}

/// Rebuild every bitboard from piece_on() and compare with the stored ones.
bool verify(const Board& b, std::string* err) {
    std::array<Bitboard, PIECE_TYPE_NB> by_type{};
    std::array<Bitboard, COLOR_NB> by_color{};

    for (int s = 0; s < 64; ++s) {
        const Piece p = b.piece_on(static_cast<Square>(s));
        if (p == Piece::None) continue;
        by_type[static_cast<int>(type_of(p))] |= square_bb(static_cast<Square>(s));
        by_color[static_cast<int>(color_of(p))] |= square_bb(static_cast<Square>(s));
    }

    for (int pt = 1; pt < PIECE_TYPE_NB; ++pt) {
        if (by_type[static_cast<std::size_t>(pt)] != b.pieces(static_cast<PieceType>(pt))) {
            *err = "type bitboard mismatch";
            return false;
        }
    }
    for (int c = 0; c < COLOR_NB; ++c) {
        if (by_color[static_cast<std::size_t>(c)] != b.pieces(static_cast<Color>(c))) {
            *err = "color bitboard mismatch";
            return false;
        }
    }
    if ((by_color[0] | by_color[1]) != b.occupancy()) {
        *err = "occupancy mismatch";
        return false;
    }
    if (popcount(b.pieces(Color::White, PieceType::King)) != 1 ||
        popcount(b.pieces(Color::Black, PieceType::King)) != 1) {
        *err = "king count";
        return false;
    }
    if (b.ep_square() != Square::None && b.piece_on(b.ep_square()) != Piece::None) {
        *err = "en passant square occupied";
        return false;
    }
    if (popcount(b.pieces(Color::White)) > 16 || popcount(b.pieces(Color::Black)) > 16) {
        *err = "too many pieces";
        return false;
    }
    return true;
}

void roundtrip(const std::string& fen) {
    Board b;
    if (!b.set_fen(fen)) {
        check(false, "set_fen accepted: " + fen);
        return;
    }
    check_eq(b.get_fen(), fen, "FEN round trip: " + fen);
    std::string err;
    check(verify(b, &err), "invariants (" + err + "): " + fen);

    // Exporting and re-importing the exported FEN must be a fixed point.
    Board c;
    check(c.set_fen(b.get_fen()), "re-parse exported FEN: " + fen);
    check_eq(c.get_fen(), fen, "second round trip: " + fen);
}

struct Step {
    const char* fen_before;
    Move move;
    const char* fen_after;
};

void apply(const std::string& fen, Move m, const std::string& expected) {
    Board b;
    check(b.set_fen(fen), "parse: " + fen);

    b.make_move(m);
    check_eq(b.get_fen(), expected, "make " + to_uci(m) + " in " + fen);
    std::string err;
    check(verify(b, &err), "invariants after make (" + err + ")");

    b.unmake_move(m);
    check_eq(b.get_fen(), fen, "unmake " + to_uci(m) + " restores " + fen);
    check(b.ply() == 0, "ply balanced");
    check(verify(b, &err), "invariants after unmake (" + err + ")");
}

void run_sequence(const std::vector<Step>& steps) {
    Board b;
    check(b.set_fen(steps.front().fen_before), "sequence parse");

    for (std::size_t i = 0; i < steps.size(); ++i) {
        check_eq(b.get_fen(), steps[i].fen_before, "sequence before step " + std::to_string(i));
        b.make_move(steps[i].move);
        check_eq(b.get_fen(), steps[i].fen_after, "sequence after step " + std::to_string(i));
        check(b.ply() == static_cast<int>(i) + 1, "sequence ply forward");
        std::string err;
        check(verify(b, &err), "sequence invariants forward (" + err + ")");
    }

    for (std::size_t i = steps.size(); i-- > 0;) {
        b.unmake_move(steps[i].move);
        check_eq(b.get_fen(), steps[i].fen_before, "sequence unmake step " + std::to_string(i));
        check(b.ply() == static_cast<int>(i), "sequence ply backward");
        std::string err;
        check(verify(b, &err), "sequence invariants backward (" + err + ")");
    }
    check(b.ply() == 0, "sequence fully unwound");
}


/// Legal moves from the engine generator.  The board test uses this to walk
/// random positions; perft_test.cpp validates the generator against the
/// published perft counts.
std::vector<Move> legal_moves_of(Board& b) {
    MoveList list;
    generate_legal(b, list);
    return std::vector<Move>(list.begin(), list.end());
}

/// Play random legal moves, then unwind everything and check that every
/// intermediate position comes back byte for byte.
int walked_plies = 0;
int walked_castles = 0;
int walked_eps = 0;
int walked_promos = 0;
int walked_captures = 0;

void random_walk(const std::string& fen, int plies, std::mt19937& rng,
                 const std::vector<Move>& forced = {}) {
    Board b;
    check(b.set_fen(fen), "walk: parse " + fen);

    std::vector<std::string> fens;
    std::vector<Move> moves;

    for (int i = 0; i < plies; ++i) {
        const std::vector<Move> legal = legal_moves_of(b);
        if (legal.empty()) break;  // mate or stalemate

        Move m;
        if (static_cast<std::size_t>(i) < forced.size()) {
            const bool ok = std::find(legal.begin(), legal.end(), forced[static_cast<std::size_t>(i)]) !=
                            legal.end();
            check(ok, "forced move is legal: " + to_uci(forced[static_cast<std::size_t>(i)]));
            if (!ok) break;
            m = forced[static_cast<std::size_t>(i)];
        } else {
            std::uniform_int_distribution<std::size_t> pick(0, legal.size() - 1);
            m = legal[pick(rng)];
        }

        fens.push_back(b.get_fen());
        moves.push_back(m);

        if (m.is_castling()) ++walked_castles;
        if (m.is_en_passant()) ++walked_eps;
        if (m.is_promotion()) ++walked_promos;
        if (b.piece_on(m.to()) != Piece::None || m.is_en_passant()) ++walked_captures;

        b.make_move(m);
        std::string err;
        if (!verify(b, &err)) {
            check(false, "walk: invariants after " + to_uci(m) + " (" + err + ")");
            return;
        }
    }

    const int depth = static_cast<int>(moves.size());
    walked_plies += depth;

    while (!moves.empty()) {
        const Move m = moves.back();
        moves.pop_back();
        const std::string before = fens.back();
        fens.pop_back();

        b.unmake_move(m);
        check_eq(b.get_fen(), before, "walk: unmake " + to_uci(m));
        std::string err;
        if (!verify(b, &err)) {
            check(false, "walk: invariants after unmake (" + err + ")");
            return;
        }
    }

    check_eq(b.get_fen(), fen, "walk: back to the starting position");
    check(b.ply() == 0, "walk: state stack empty");
}

}  // namespace

int main() {
    // --- FEN fixtures ----------------------------------------------------
    const std::string startpos =
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
    const std::string kiwipete =
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";
    const std::string kiwipete_w_castled =
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R4RK1 b kq - 1 1";
    const std::string kiwipete_both_castled =
        "r4rk1/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R4RK1 w - - 2 2";
    const std::string rooks = "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1";
    const std::string promo_board = "r3k3/1P6/8/8/8/8/8/4K3 w - - 0 1";
    const std::string ep_position =
        "rnbqkbnr/ppp1pppp/8/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 3";

    // --- FEN round trip --------------------------------------------------
    roundtrip(startpos);
    roundtrip(kiwipete);
    roundtrip(kiwipete_w_castled);
    roundtrip(kiwipete_both_castled);
    roundtrip(rooks);
    roundtrip(ep_position);
    roundtrip("8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1");
    roundtrip("r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1");
    roundtrip("rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8");
    roundtrip("r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10");
    roundtrip("n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1");
    roundtrip("8/8/8/8/8/8/8/K6k w - - 0 1");
    roundtrip("4k3/8/8/8/8/8/8/4K3 w - - 0 1");

    // Short FEN (four fields) and extra whitespace normalise to the full form.
    {
        Board b;
        check(b.set_fen("4k3/8/8/8/8/8/8/4K3 w - -"), "four field FEN");
        check_eq(b.get_fen(), "4k3/8/8/8/8/8/8/4K3 w - - 0 1", "four field FEN output");
        check(b.set_fen("4k3/8/8/8/8/8/8/4K3   w  -  -  7   12"), "extra spaces");
        check_eq(b.get_fen(), "4k3/8/8/8/8/8/8/4K3 w - - 7 12", "extra spaces output");
    }

    // --- make/unmake: every special rule --------------------------------
    apply(kiwipete, Move(Square::E1, Square::G1, MoveFlag::Castling), kiwipete_w_castled);
    apply(kiwipete, Move(Square::E1, Square::C1, MoveFlag::Castling),
          "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/2KR3R b kq - 1 1");
    apply(kiwipete_w_castled, Move(Square::E8, Square::G8, MoveFlag::Castling),
          kiwipete_both_castled);
    apply(kiwipete_w_castled, Move(Square::E8, Square::C8, MoveFlag::Castling),
          "2kr3r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R4RK1 w - - 2 2");

    // En passant capture.
    apply(ep_position, Move(Square::E5, Square::D6, MoveFlag::EnPassant),
          "rnbqkbnr/ppp1pppp/3P4/8/8/8/PPPP1PPP/RNBQKBNR b KQkq - 0 3");

    // Promotions: with and without capture.
    apply(promo_board, Move(Square::B7, Square::A8, MoveFlag::Promotion, PieceType::Queen),
          "Q3k3/8/8/8/8/8/8/4K3 b - - 0 1");
    apply(promo_board, Move(Square::B7, Square::B8, MoveFlag::Promotion, PieceType::Queen),
          "rQ2k3/8/8/8/8/8/8/4K3 b - - 0 1");
    apply(promo_board, Move(Square::B7, Square::B8, MoveFlag::Promotion, PieceType::Knight),
          "rN2k3/8/8/8/8/8/8/4K3 b - - 0 1");

    // Rook captures a rook on a corner: both the mover's and the victim's
    // castling rights disappear.
    apply(rooks, Move(Square::A1, Square::A8), "R3k2r/8/8/8/8/8/8/4K2R b Kk - 0 1");
    // Rook move: only the mover's right disappears, the clock keeps counting.
    apply(rooks, Move(Square::H1, Square::H4), "r3k2r/8/8/8/7R/8/8/R3K3 b Qkq - 1 1");
    // King move: both of its rights disappear.
    apply(rooks, Move(Square::E1, Square::E2), "r3k2r/8/8/8/8/8/4K3/R6R b kq - 1 1");

    // Double pawn push sets the en passant square, quiet knight move does not.
    apply(startpos, Move(Square::E2, Square::E4),
          "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1");
    apply(startpos, Move(Square::G1, Square::F3),
          "rnbqkbnr/pppppppp/8/8/8/5N2/PPPPPPPP/RNBQKB1R b KQkq - 1 1");
    // Capture resets the halfmove clock.
    apply(kiwipete, Move(Square::D5, Square::E6),
          "r3k2r/p1ppqpb1/bn2Pnp1/4N3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R b KQkq - 0 1");

    // --- sequences --------------------------------------------------------
    run_sequence({
        {startpos.c_str(), Move(Square::E2, Square::E4),
         "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1"},
        {"rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1",
         Move(Square::D7, Square::D5),
         "rnbqkbnr/ppp1pppp/8/3p4/4P3/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 2"},
        {"rnbqkbnr/ppp1pppp/8/3p4/4P3/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 2",
         Move(Square::E4, Square::D5),
         "rnbqkbnr/ppp1pppp/8/3P4/8/8/PPPP1PPP/RNBQKBNR b KQkq - 0 2"},
    });

    // A real en passant capture needs a pawn on the fifth rank.
    run_sequence({
        {startpos.c_str(), Move(Square::E2, Square::E4),
         "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1"},
        {"rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1",
         Move(Square::A7, Square::A6),
         "rnbqkbnr/1ppppppp/p7/8/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2"},
        {"rnbqkbnr/1ppppppp/p7/8/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2",
         Move(Square::E4, Square::E5),
         "rnbqkbnr/1ppppppp/p7/4P3/8/8/PPPP1PPP/RNBQKBNR b KQkq - 0 2"},
        {"rnbqkbnr/1ppppppp/p7/4P3/8/8/PPPP1PPP/RNBQKBNR b KQkq - 0 2",
         Move(Square::D7, Square::D5),
         "rnbqkbnr/1pp1pppp/p7/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 3"},
        {"rnbqkbnr/1pp1pppp/p7/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 3",
         Move(Square::E5, Square::D6, MoveFlag::EnPassant),
         "rnbqkbnr/1pp1pppp/p2P4/8/8/8/PPPP1PPP/RNBQKBNR b KQkq - 0 3"},
    });

    run_sequence({
        {kiwipete.c_str(), Move(Square::E1, Square::G1, MoveFlag::Castling),
         kiwipete_w_castled.c_str()},
        {kiwipete_w_castled.c_str(), Move(Square::E8, Square::G8, MoveFlag::Castling),
         kiwipete_both_castled.c_str()},
        {kiwipete_both_castled.c_str(), Move(Square::D5, Square::E6),
         "r4rk1/p1ppqpb1/bn2Pnp1/4N3/1p2P3/2N2Q1p/PPPBBPPP/R4RK1 b - - 0 2"},
    });

    // --- attacks and check detection -------------------------------------
    {
        Board b;
        check(b.set_fen(startpos), "startpos for attack tests");
        check(!b.in_check(), "startpos not in check");
        check(b.is_square_attacked(Square::E3, Color::White), "e3 attacked by pawn");
        check(b.is_square_attacked(Square::F3, Color::White), "f3 attacked by pawn");
        check(!b.is_square_attacked(Square::E4, Color::White), "e4 not attacked");
        check(b.is_square_attacked(Square::A6, Color::Black), "a6 attacked by b7 pawn");
        check(!b.is_square_attacked(Square::A3, Color::Black), "a3 not attacked");
        check(!b.is_square_attacked(Square::F3, Color::Black), "f3 not attacked by black");
    }
    {
        Board b;
        check(b.set_fen("4k3/8/8/8/8/8/3p4/4K3 w - - 0 1"), "pawn check position");
        check(b.in_check(), "black pawn on d2 checks e1");
    }
    {
        Board b;
        check(b.set_fen("4k3/8/8/8/7b/8/8/4K3 w - - 0 1"), "bishop check position");
        check(b.in_check(), "bishop h4 checks e1");
    }
    {
        Board b;
        check(b.set_fen("4k3/8/8/8/8/5n2/8/4K3 w - - 0 1"), "knight check position");
        check(b.in_check(), "knight f3 checks e1");
    }
    {
        Board b;
        check(b.set_fen("4k3/8/8/8/8/8/8/4K2r w - - 0 1"), "rook check position");
        check(b.in_check(), "rook h1 checks e1");
    }
    {
        Board b;
        check(b.set_fen(kiwipete), "kiwipete for check tests");
        check(!b.in_check(), "kiwipete white not in check");
        check(!b.in_check(Color::Black), "kiwipete black not in check");
        check(b.is_square_attacked(Square::E8, Color::White) == false, "kiwipete e8 safe");
    }
    {
        Board b;
        check(b.set_fen(rooks), "rooks for check test");
        check(!b.in_check(), "rooks: white not in check");
        b.make_move(Move(Square::A1, Square::A8));
        check(b.in_check(), "after Rxa8 black is in check");
        check(b.in_check(Color::Black), "black king checked");
        b.unmake_move(Move(Square::A1, Square::A8));
        check(!b.in_check(Color::Black), "check is gone after unmake");
    }
    // En passant target is attacked like any other square.
    {
        Board b;
        check(b.set_fen(ep_position), "ep for attack test");
        check(b.is_square_attacked(Square::D6, Color::White), "d6 attacked by e5 pawn");
        check(b.ep_square() == Square::D6, "ep square is d6");
    }

    // --- en passant: FEN rules and pins ----------------------------------
    {
        // FIDE/FEN: the en passant square is recorded whenever a double push
        // happened, even when the capturing pawn is pinned (or absent).  Here
        // the only black pawn that could capture is pinned along the fourth
        // rank by the white queen: e4xd3 would expose the king on a4.
        Board b;
        check(b.set_fen("8/8/8/8/k2Pp2Q/8/8/4K3 b - d3 0 1"), "pinned ep FEN is accepted");
        check(b.ep_square() == Square::D3, "pinned ep square kept");
        check_eq(b.get_fen(), "8/8/8/8/k2Pp2Q/8/8/4K3 b - d3 0 1",
                 "pinned ep FEN round trip");

        const std::vector<Move> pinned = legal_moves_of(b);
        check(std::find(pinned.begin(), pinned.end(),
                        Move(Square::E4, Square::D3, MoveFlag::EnPassant)) == pinned.end(),
              "pinned ep capture is not generated");

        // Same geometry, king off the fourth rank: the capture is legal.
        Board c;
        check(c.set_fen("k7/8/8/8/3Pp2Q/8/8/4K3 b - d3 0 1"), "unpinned ep FEN is accepted");
        const std::vector<Move> free = legal_moves_of(c);
        check(std::find(free.begin(), free.end(),
                        Move(Square::E4, Square::D3, MoveFlag::EnPassant)) != free.end(),
              "unpinned ep capture is generated");

        // No adjacent enemy pawn: still stored and round-tripped, but no
        // en passant move exists (there is nobody to capture).
        Board d;
        check(d.set_fen("4k3/8/8/3p4/8/8/8/4K3 w - d6 0 1"), "uncapturable ep FEN");
        check_eq(d.get_fen(), "4k3/8/8/3p4/8/8/8/4K3 w - d6 0 1",
                 "uncapturable ep round trip");
        const std::vector<Move> none = legal_moves_of(d);
        check(std::none_of(none.begin(), none.end(),
                           [](Move m) { return m.is_en_passant(); }),
              "no ep capture when no pawn is adjacent");
    }

    // --- malformed FENs are rejected -------------------------------------
    const char* bad_fens[] = {
        "",
        "8/8/8/8/8/8/8/8 w - - 0 1",
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq",
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP w KQkq - 0 1",
        "rnbqkbnr/ppppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR x KQkq - 0 1",
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQxq - 0 1",
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq e4 0 1",
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq e6 0 1",
        "4k3/8/8/8/8/8/8/4K2p w - - 0 1",
        "4k3/8/8/8/8/8/8/4KK2 w - - 0 1",
        "4k3/8/8/8/8/8/8/4K3 w KQ - 0 1",
        "4k3/8/8/8/8/8/8/4K3 w - - 0 1 extra",
        "4k3/8/8/8/8/8/8/4K3 w - - -1 1",
        "4k3/8/8/8/8/8/8/4K3 w - - 0 0",
    };
    for (const char* fen : bad_fens) {
        Board b;
        check(!b.set_fen(fen), std::string("rejects: ") + fen);
    }

    // A rejected FEN must not damage the board that was already loaded.
    {
        Board b;
        check(b.set_fen(startpos), "transactional: load startpos");
        check(!b.set_fen("this is not a fen"), "transactional: reject garbage");
        check_eq(b.get_fen(), startpos, "transactional: board unchanged");
    }

    // --- piece bookkeeping helpers ---------------------------------------
    {
        Board b;
        check(b.set_fen(startpos), "startpos for bookkeeping");
        check(b.king_square(Color::White) == Square::E1, "white king e1");
        check(b.king_square(Color::Black) == Square::E8, "black king e8");
        check(b.piece_on(Square::A1) == Piece::WhiteRook, "a1 white rook");
        check(b.piece_on(Square::D8) == Piece::BlackQueen, "d8 black queen");
        check(b.piece_on(Square::D4) == Piece::None, "d4 empty");
        check(popcount(b.occupancy()) == 32, "32 pieces");
        check(popcount(b.pieces(Color::White)) == 16, "16 white pieces");
        check(popcount(b.pieces(PieceType::Pawn)) == 16, "16 pawns");
        check(b.side_to_move() == Color::White, "white to move");
        check(b.halfmove_clock() == 0 && b.fullmove_number() == 1, "clocks");
        check(b.has_non_pawn_material(Color::White), "startpos white has non-pawn material");
        check(b.has_non_pawn_material(Color::Black), "startpos black has non-pawn material");

        Board kp;
        check(kp.set_fen("4k3/4p3/8/8/8/8/4P3/4K3 w - - 0 1"), "parse king+pawn board");
        check(!kp.has_non_pawn_material(Color::White), "K+P white has no non-pawn material");
        check(!kp.has_non_pawn_material(Color::Black), "K+P black has no non-pawn material");
    }

    // --- null move: make_null_move / unmake_null_move ----------------------
    {
        // With en passant square (White to move, ep = d6)
        Board b;
        check(b.set_fen(ep_position), "null move: parse ep position");
        const std::uint64_t orig_key = b.key();
        const std::string orig_fen = b.get_fen();

        b.make_null_move();
        check(b.side_to_move() == Color::Black, "null move: side flips to black");
        check(b.ep_square() == Square::None, "null move: ep_square cleared");
        check(b.ply() == 1, "null move: ply increments");
        check(b.key() != orig_key, "null move: Zobrist key changes");
        check(b.key() == zobrist::compute_key(b),
              "null move: Zobrist key matches compute_key after make");
        std::string err;
        check(verify(b, &err), "null move: board invariants after make (" + err + ")");

        b.unmake_null_move();
        check(b.side_to_move() == Color::White, "null move: side restored to white");
        check(b.ep_square() == Square::D6, "null move: ep_square d6 restored");
        check(b.ply() == 0, "null move: ply restored to 0");
        check(b.key() == orig_key, "null move: Zobrist key restored");
        check(b.key() == zobrist::compute_key(b),
              "null move: Zobrist key matches compute_key after unmake");
        check_eq(b.get_fen(), orig_fen, "null move: FEN restored verbatim");
        check(verify(b, &err), "null move: board invariants after unmake (" + err + ")");

        // Black to move with ep_square after 1. e4
        Board b2;
        check(b2.set_fen(startpos), "null move: parse startpos");
        b2.make_move(Move(Square::E2, Square::E4));
        const std::uint64_t after_e4_key = b2.key();
        const std::string after_e4_fen = b2.get_fen();
        check(b2.ep_square() == Square::E3, "null move: e3 set after 1.e4");

        b2.make_null_move();
        check(b2.side_to_move() == Color::White, "null move: black -> white");
        check(b2.ep_square() == Square::None, "null move: e3 cleared");
        check(b2.fullmove_number() == 2, "null move: fullmove increments on black pass");
        check(b2.key() == zobrist::compute_key(b2), "null move: black pass Zobrist matches");

        b2.unmake_null_move();
        check(b2.ep_square() == Square::E3, "null move: e3 restored");
        check(b2.key() == after_e4_key, "null move: key restored after black pass");
        check_eq(b2.get_fen(), after_e4_fen, "null move: FEN restored after black pass");
        b2.unmake_move(Move(Square::E2, Square::E4));
        check_eq(b2.get_fen(), startpos, "null move: full unwind back to startpos");
    }

    // --- Static Exchange Evaluation (see_ge) -------------------------------
    {
        // Free capture: PxQ
        Board b1;
        check(b1.set_fen("4k3/8/8/3q4/4P3/8/8/4K3 w - - 0 1"), "see: free queen");
        const Move pxq(Square::E4, Square::D5);
        check(b1.see_ge(pxq, 0), "see: PxQ >= 0");
        check(b1.see_ge(pxq, 900), "see: PxQ >= 900");
        check(!b1.see_ge(pxq, 901), "see: PxQ < 901");

        // Equal capture defended once: RxR defended by R
        Board b2;
        check(b2.set_fen("3rk3/8/8/3r4/8/8/8/3RK3 w - - 0 1"), "see: RxR defended");
        const Move rxr(Square::D1, Square::D5);
        check(b2.see_ge(rxr, 0), "see: RxR >= 0");
        check(!b2.see_ge(rxr, 1), "see: RxR < 1");

        // Losing capture: RxP defended by pawn (poisoned pawn)
        Board b3;
        check(b3.set_fen("r3k3/8/p7/1p6/8/8/8/1R2K3 w - - 0 1"), "see: poisoned pawn");
        const Move rxp(Square::B1, Square::B5);
        check(!b3.see_ge(rxp, 0), "see: RxP defended by pawn < 0");
        check(b3.see_ge(rxp, -400), "see: RxP >= -400");
        check(!b3.see_ge(rxp, -399), "see: RxP < -399");

        // X-ray battery: White R+R on d1/d2 vs Black R on d5 defended by R on d8
        Board b4;
        check(b4.set_fen("3rk3/8/8/3r4/8/8/3R4/3RK3 w - - 0 1"), "see: x-ray battery");
        const Move d2xd5(Square::D2, Square::D5);
        check(b4.see_ge(d2xd5, 0), "see: R+R battery wins >= 0");
        check(b4.see_ge(d2xd5, 500), "see: R+R battery wins >= 500");
        check(!b4.see_ge(d2xd5, 501), "see: R+R battery < 501");

        // En passant capture: e5xd6 defended by c7 pawn -> net 0
        Board b5;
        check(b5.set_fen("4k3/2p5/8/3pP3/8/8/8/4K3 w - d6 0 1"), "see: en passant defended");
        const Move ep_cap(Square::E5, Square::D6, MoveFlag::EnPassant);
        check(b5.see_ge(ep_cap, 0), "see: ep capture defended by pawn >= 0");
        check(!b5.see_ge(ep_cap, 1), "see: ep capture defended by pawn < 1");

        // Promotion capture into defended square: e7xd8=Q defended by Rd8's neighbor Rf8
        Board b6;
        check(b6.set_fen("3qkr2/4P3/8/8/8/8/8/4K3 w - - 0 1"), "see: defended promo capture");
        const Move promo_cap(Square::E7, Square::D8, MoveFlag::Promotion, PieceType::Queen);
        // Gains Q (900) + Promo (900 - 100) = 1700, loses Q (900) -> net +800
        check(b6.see_ge(promo_cap, 800), "see: promo capture net +800");
        check(!b6.see_ge(promo_cap, 801), "see: promo capture < 801");
    }

    // --- Magic Bitboards vs ray reference ---------------------------------
    {
        std::mt19937_64 magic_rng(0x9E3779B97F4A7C15ULL);
        bool all_match = true;
        for (int sq = 0; sq < SQUARE_NB; ++sq) {
            const Square s = static_cast<Square>(sq);
            const Bitboard fixed_occs[] = {BB_EMPTY, BB_ALL, FILE_A_BB | RANK_1_BB,
                                           FILE_H_BB | RANK_8_BB};
            for (const Bitboard occ : fixed_occs) {
                if (bishop_attacks(s, occ) != bishop_attacks_ref(s, occ) ||
                    rook_attacks(s, occ) != rook_attacks_ref(s, occ) ||
                    queen_attacks(s, occ) !=
                        (bishop_attacks_ref(s, occ) | rook_attacks_ref(s, occ))) {
                    all_match = false;
                }
            }
            for (int trial = 0; trial < 200; ++trial) {
                const Bitboard occ = magic_rng() & magic_rng();
                if (bishop_attacks(s, occ) != bishop_attacks_ref(s, occ) ||
                    rook_attacks(s, occ) != rook_attacks_ref(s, occ) ||
                    queen_attacks(s, occ) !=
                        (bishop_attacks_ref(s, occ) | rook_attacks_ref(s, occ))) {
                    all_match = false;
                }
            }
        }
        check(all_match, "magic bitboards match reference ray generator on all 64 squares");
    }

    // --- random walks: make/unmake at depth -------------------------------
    {
        // Known move counts give an independent sanity check that the board
        // and the slow generator agree with chess reality.
        {
            Board b;
            check(b.set_fen(startpos), "startpos move count");
            check(legal_moves_of(b).size() == 20, "startpos has 20 legal moves");
        }
        {
            Board b;
            check(b.set_fen(kiwipete), "kiwipete move count");
            const std::vector<Move> legal = legal_moves_of(b);
            check(legal.size() == 48, "kiwipete has 48 legal moves");
            const auto castles =
                std::count_if(legal.begin(), legal.end(), [](Move m) { return m.is_castling(); });
            check(castles == 2, "kiwipete has 2 castling moves");
        }
        {
            Board b;
            check(b.set_fen(ep_position), "ep move count");
            const std::vector<Move> legal = legal_moves_of(b);
            const auto eps = std::count_if(legal.begin(), legal.end(),
                                           [](Move m) { return m.is_en_passant(); });
            check(eps == 1, "ep position has exactly 1 en passant capture");
            check(std::find(legal.begin(), legal.end(), Move(Square::E5, Square::D6,
                                                             MoveFlag::EnPassant)) != legal.end(),
                  "ep move is e5d6");
        }

        std::mt19937 rng(20261214);
        random_walk(startpos, 150, rng);
        random_walk(kiwipete, 150, rng);
        random_walk("8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 150, rng);
        random_walk("n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1", 150, rng);
        random_walk("r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", 150, rng);

        // Force the special moves early so the state stack is exercised with
        // castling / en passant in the history, not just as a single move.
        random_walk(kiwipete, 120, rng,
                    {Move(Square::E1, Square::G1, MoveFlag::Castling),
                     Move(Square::E8, Square::G8, MoveFlag::Castling)});
        random_walk(kiwipete, 120, rng,
                    {Move(Square::E1, Square::C1, MoveFlag::Castling),
                     Move(Square::E8, Square::C8, MoveFlag::Castling)});
        random_walk(ep_position, 120, rng,
                    {Move(Square::E5, Square::D6, MoveFlag::EnPassant)});
    }

    if (failures == 0) {
        std::printf("ALL %d CHECKS PASSED\n", checks);
        std::printf("  random walk plies: %d (castles %d, ep %d, promotions %d, captures %d)\n",
                    walked_plies, walked_castles, walked_eps, walked_promos, walked_captures);
        return 0;
    }
    std::printf("%d / %d CHECKS FAILED\n", failures, checks);
    return 1;
}
