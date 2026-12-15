// ---------------------------------------------------------------------------
// Ultrachess - Zobrist hashing tests.
//
// The contract under test: the key maintained incrementally by
// make_move()/unmake_move() is always identical to zobrist::compute_key()
// rebuilt from scratch.  That is checked after every single move and unmake of
// an exhaustive walk over positions that contain castling, en passant and
// promotions, and by the unit tests below for the individual contributions.
// ---------------------------------------------------------------------------

#include "board.hpp"
#include "movegen.hpp"
#include "types.hpp"
#include "zobrist.hpp"

#include <cstdint>
#include <cstdio>
#include <set>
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

constexpr const char* STARTPOS =
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
constexpr const char* KIWIPETE =
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";
constexpr const char* POSITION3 = "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1";
constexpr const char* POSITION4 =
    "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1";
constexpr const char* POSITION5 =
    "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8";
constexpr const char* ALL_PROMOTIONS = "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1";
constexpr const char* EN_PASSANT =
    "rnbqkbnr/ppp1pppp/8/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 3";
constexpr const char* CASTLING_ROOKS = "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1";

struct WalkCounters {
    long nodes = 0;
    long castles = 0;
    long eps = 0;
    long promotions = 0;
};

/// Plays every legal move tree up to `depth`, verifying the incremental key
/// against the from-scratch one after every make and every unmake.
void walk(Board& b, int depth, WalkCounters& c) {
    MoveList moves;
    generate_legal(b, moves);

    for (const Move m : moves) {
        b.make_move(m);
        ++c.nodes;
        if (m.is_castling()) ++c.castles;
        if (m.is_en_passant()) ++c.eps;
        if (m.is_promotion()) ++c.promotions;

        ++checks;
        if (b.key() != zobrist::compute_key(b)) {
            ++failures;
            std::printf("FAIL: key after make %s: %016llx != %016llx (%s)\n", to_uci(m).c_str(),
                        static_cast<unsigned long long>(b.key()),
                        static_cast<unsigned long long>(zobrist::compute_key(b)),
                        b.get_fen().c_str());
        }

        if (depth > 1) walk(b, depth - 1, c);

        b.unmake_move(m);
        ++checks;
        if (b.key() != zobrist::compute_key(b)) {
            ++failures;
            std::printf("FAIL: key after unmake %s: %016llx != %016llx (%s)\n", to_uci(m).c_str(),
                        static_cast<unsigned long long>(b.key()),
                        static_cast<unsigned long long>(zobrist::compute_key(b)),
                        b.get_fen().c_str());
        }
    }
}

std::uint64_t key_of(const char* fen) {
    Board b;
    check(b.set_fen(fen), std::string("parse: ") + fen);
    return b.key();
}

}  // namespace

int main() {
    // --- table sanity ------------------------------------------------------
    {
        std::set<std::uint64_t> seen;
        bool all_nonzero = true;

        for (int p = 0; p < PIECE_COUNT; ++p) {
            for (int s = 0; s < SQUARE_NB; ++s) {
                const std::uint64_t k =
                    zobrist::piece(static_cast<Piece>(p), static_cast<Square>(s));
                if (k == 0) all_nonzero = false;
                seen.insert(k);
            }
        }
        check(all_nonzero, "every piece/square key is non-zero");
        check(seen.size() == static_cast<std::size_t>(PIECE_COUNT * SQUARE_NB),
              "all 768 piece/square keys are distinct");

        std::set<std::uint64_t> other;
        for (int rights = 1; rights < 16; ++rights) {
            const std::uint64_t k = zobrist::castling(rights);
            if (k == 0) all_nonzero = false;
            other.insert(k);
        }
        check(other.size() == 15, "the 15 non-empty castling masks have distinct keys");
        check(zobrist::castling(0) == 0, "no castling rights contributes nothing");

        std::set<std::uint64_t> files;
        for (int f = 0; f < FILE_NB; ++f) {
            const std::uint64_t k = zobrist::en_passant(static_cast<File>(f));
            if (k == 0) all_nonzero = false;
            files.insert(k);
        }
        check(files.size() == FILE_NB, "the 8 en passant file keys are distinct");

        const std::uint64_t side = zobrist::side();
        check(side != 0, "the side-to-move key is non-zero");
        other.insert(side);
        for (const std::uint64_t k : files) other.insert(k);
        check(other.size() == 15 + FILE_NB + 1, "castling/en-passant/side keys are mutually distinct");

        // No overlap between the piece/square table and the other tables.
        std::size_t overlap = 0;
        for (const std::uint64_t k : other) overlap += seen.count(k);
        check(overlap == 0, "piece keys do not collide with the position-level keys");
        check(all_nonzero, "all keys are non-zero");
    }

    // --- key is a pure function of the position -----------------------------
    {
        // Every fixture: the key built by set_fen agrees with compute_key().
        const char* fens[] = {STARTPOS, KIWIPETE, POSITION3, POSITION4, POSITION5,
                              ALL_PROMOTIONS, EN_PASSANT, CASTLING_ROOKS};
        for (const char* fen : fens) {
            Board b;
            check(b.set_fen(fen), std::string("parse: ") + fen);
            check(b.key() == zobrist::compute_key(b), std::string("fresh key: ") + fen);
        }

        // Side to move matters.
        check(key_of("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1") !=
                  key_of("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR b KQkq - 0 1"),
              "side to move changes the key");

        // Castling rights matter, individually and in combination.
        check(key_of("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1") !=
                  key_of("r3k2r/8/8/8/8/8/8/R3K2R w KQk - 0 1"),
              "losing one castling right changes the key");
        check(key_of("r3k2r/8/8/8/8/8/8/R3K2R w KQ - 0 1") !=
                  key_of("r3k2r/8/8/8/8/8/8/R3K2R w Q - 0 1"),
              "white king side right changes the key");
        check(key_of("r3k2r/8/8/8/8/8/8/R3K2R w KQ - 0 1") !=
                  key_of("r3k2r/8/8/8/8/8/8/R3K2R w - - 0 1"),
              "having castling rights changes the key");

        // En passant matters.
        check(key_of("rnbqkbnr/ppp1pppp/8/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 3") !=
                  key_of("rnbqkbnr/ppp1pppp/8/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq - 0 3"),
              "en passant square changes the key");

        // Clocks do not matter: setting them differently must not move the key.
        check(key_of("r3k2r/8/8/8/8/8/8/R3K2R w KQ - 0 1") ==
                  key_of("r3k2r/8/8/8/8/8/8/R3K2R w KQ - 37 80"),
              "clocks are not part of the key");
    }

    // --- transpositions reach the same key ----------------------------------
    {
        Board b;
        check(b.set_fen(STARTPOS), "startpos for transposition");
        const std::uint64_t start_key = b.key();

        // 1.Nf3 Nf6 2.Ng1 Ng8: back to the same position, different clocks.
        const Move shuffle[] = {Move(Square::G1, Square::F3), Move(Square::G8, Square::F6),
                                Move(Square::F3, Square::G1), Move(Square::F6, Square::G8)};
        for (const Move m : shuffle) {
            b.make_move(m);
            check(b.key() == zobrist::compute_key(b), "key during knight shuffle");
        }
        check(b.halfmove_clock() == 4, "shuffle moved the clock");
        check(b.key() == start_key, "knight shuffle transposes back to the start key");

        for (int i = 3; i >= 0; --i) b.unmake_move(shuffle[i]);
        check(b.key() == start_key, "unshuffling restores the key");
        check(b.get_fen() == STARTPOS, "unshuffling restores the FEN");
    }

    // --- null move Zobrist round-trip ---------------------------------------
    {
        const char* null_fens[] = {STARTPOS, KIWIPETE, EN_PASSANT};
        for (const char* fen : null_fens) {
            Board b;
            check(b.set_fen(fen), std::string("null zobrist parse: ") + fen);
            const std::uint64_t k0 = b.key();

            b.make_null_move();
            check(b.key() == zobrist::compute_key(b),
                  std::string("null make matches compute_key: ") + fen);
            check(b.key() != k0, std::string("null make changes key: ") + fen);

            // Play a real move after the null move, then unwind both.
            MoveList legal;
            generate_legal(b, legal);
            check(!legal.empty(), "null zobrist: has legal moves");
            if (!legal.empty()) {
                const Move reply = legal[0];
                b.make_move(reply);
                check(b.key() == zobrist::compute_key(b), "null + reply key matches compute_key");
                b.unmake_move(reply);
                check(b.key() == zobrist::compute_key(b), "unmake reply restores null key");
            }

            b.unmake_null_move();
            check(b.key() == k0, std::string("null unmake restores original key: ") + fen);
            check(b.key() == zobrist::compute_key(b),
                  std::string("null unmake matches compute_key: ") + fen);
            check(b.get_fen() == fen, std::string("null unmake restores FEN: ") + fen);
        }
    }

    // --- exhaustive walks ----------------------------------------------------
    {
        struct Case {
            const char* fen;
            int depth;
        };
        const Case cases[] = {
            {STARTPOS, 3},       {KIWIPETE, 3},   {POSITION3, 4},      {POSITION4, 3},
            {POSITION5, 3},      {ALL_PROMOTIONS, 3}, {EN_PASSANT, 4}, {CASTLING_ROOKS, 3},
        };

        WalkCounters total;
        for (const Case& c : cases) {
            Board b;
            check(b.set_fen(c.fen), std::string("walk parse: ") + c.fen);
            const std::uint64_t root_key = b.key();

            WalkCounters local;
            walk(b, c.depth, local);

            total.nodes += local.nodes;
            total.castles += local.castles;
            total.eps += local.eps;
            total.promotions += local.promotions;

            check(b.key() == root_key, std::string("walk restored the key: ") + c.fen);
            check(b.key() == zobrist::compute_key(b), std::string("walk restored from scratch: ") + c.fen);
            check(b.get_fen() == c.fen, std::string("walk restored the FEN: ") + c.fen);
        }

        // Make sure the walk actually exercised every special rule.
        check(total.castles > 0, "walk covered castling");
        check(total.eps > 0, "walk covered en passant");
        check(total.promotions > 0, "walk covered promotions");

        std::printf("walked %ld positions (castles %ld, ep %ld, promotions %ld), 2 key checks each\n",
                    total.nodes, total.castles, total.eps, total.promotions);
    }

    if (failures == 0) {
        std::printf("ALL %d ZOBRIST CHECKS PASSED\n", checks);
        return 0;
    }

    std::printf("%d / %d ZOBRIST CHECKS FAILED\n", failures, checks);
    return 1;
}
