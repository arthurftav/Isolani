#include "bitboard.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <utility>

namespace uc {
namespace {

// ---------------------------------------------------------------------------
// Ray directions
// ---------------------------------------------------------------------------
//
// RAYS[d][s] holds every square reachable from `s` walking in direction `d`,
// excluding `s` itself.  Directions that increase the square index (north,
// east, north-east, north-west) are traversed from low to high bits, so the
// nearest blocker is their least significant bit; the others need the most
// significant bit.

constexpr int RAY_N = 0;
constexpr int RAY_S = 1;
constexpr int RAY_E = 2;
constexpr int RAY_W = 3;
constexpr int RAY_NE = 4;
constexpr int RAY_NW = 5;
constexpr int RAY_SE = 6;
constexpr int RAY_SW = 7;

struct RaySpec {
    int file_delta;
    int rank_delta;
    bool towards_higher_squares;
};

constexpr RaySpec RAY_SPECS[8] = {
    {0, 1, true},    // N
    {0, -1, false},  // S
    {1, 0, true},    // E
    {-1, 0, false},  // W
    {1, 1, true},    // NE
    {-1, 1, true},   // NW
    {1, -1, false},  // SE
    {-1, -1, false}, // SW
};

constexpr int RAY_OPPOSITE[8] = {RAY_S, RAY_N, RAY_W, RAY_E, RAY_SW, RAY_SE, RAY_NW, RAY_NE};

constexpr std::array<std::array<Bitboard, SQUARE_NB>, 8> make_rays() {
    std::array<std::array<Bitboard, SQUARE_NB>, 8> rays{};

    for (int d = 0; d < 8; ++d) {
        for (int s = 0; s < SQUARE_NB; ++s) {
            const int file0 = s & 7;
            const int rank0 = s >> 3;

            Bitboard ray = BB_EMPTY;
            for (int f = file0 + RAY_SPECS[d].file_delta, r = rank0 + RAY_SPECS[d].rank_delta;
                 f >= 0 && f < 8 && r >= 0 && r < 8;
                 f += RAY_SPECS[d].file_delta, r += RAY_SPECS[d].rank_delta) {
                ray |= Bitboard{1} << (r * 8 + f);
            }
            rays[d][s] = ray;
        }
    }
    return rays;
}

constexpr auto RAYS = make_rays();

// ---------------------------------------------------------------------------
// Leaper tables
// ---------------------------------------------------------------------------

constexpr std::array<Bitboard, SQUARE_NB> make_step_table(
    const std::array<std::pair<int, int>, 8>& deltas, int count) {
    std::array<Bitboard, SQUARE_NB> table{};

    for (int s = 0; s < SQUARE_NB; ++s) {
        const int file0 = s & 7;
        const int rank0 = s >> 3;

        Bitboard attacks = BB_EMPTY;
        for (int i = 0; i < count; ++i) {
            const int f = file0 + deltas[static_cast<std::size_t>(i)].first;
            const int r = rank0 + deltas[static_cast<std::size_t>(i)].second;
            if (f >= 0 && f < 8 && r >= 0 && r < 8) {
                attacks |= Bitboard{1} << (r * 8 + f);
            }
        }
        table[s] = attacks;
    }
    return table;
}

constexpr std::array<std::pair<int, int>, 8> KNIGHT_DELTAS = {{
    {1, 2}, {2, 1}, {2, -1}, {1, -2}, {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2},
}};

constexpr std::array<std::pair<int, int>, 8> KING_DELTAS = {{
    {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1},
}};

constexpr auto KNIGHT_ATTACKS = make_step_table(KNIGHT_DELTAS, 8);
constexpr auto KING_ATTACKS = make_step_table(KING_DELTAS, 8);

// ---------------------------------------------------------------------------
// Pawn tables
// ---------------------------------------------------------------------------

constexpr std::array<std::array<Bitboard, SQUARE_NB>, COLOR_NB> make_pawn_attacks() {
    std::array<std::array<Bitboard, SQUARE_NB>, COLOR_NB> table{};

    for (int s = 0; s < SQUARE_NB; ++s) {
        const Bitboard b = Bitboard{1} << s;

        // White moves north (higher indices): NW = +7, NE = +9.
        table[0][s] = ((b << 7) & ~FILE_H_BB) | ((b << 9) & ~FILE_A_BB);
        // Black moves south: SE = -7, SW = -9.
        table[1][s] = ((b >> 7) & ~FILE_A_BB) | ((b >> 9) & ~FILE_H_BB);
    }
    return table;
}

constexpr auto PAWN_ATTACKS = make_pawn_attacks();

// ---------------------------------------------------------------------------
// Between / line tables
// ---------------------------------------------------------------------------
//
// For two aligned squares a and b, with d the direction from a to b:
//
//   RAYS[d][a] = squares strictly between a and b, then b, then beyond b
//   RAYS[d][b] = squares beyond b
//
// so the strictly-between set is the symmetric difference without b.

constexpr std::array<std::array<Bitboard, SQUARE_NB>, SQUARE_NB> make_between() {
    std::array<std::array<Bitboard, SQUARE_NB>, SQUARE_NB> table{};

    for (int a = 0; a < SQUARE_NB; ++a) {
        for (int b = 0; b < SQUARE_NB; ++b) {
            if (a == b) continue;

            for (int d = 0; d < 8; ++d) {
                if ((RAYS[d][a] & square_bb(static_cast<Square>(b))) == 0) continue;

                table[a][b] = RAYS[d][a] ^ RAYS[d][b] ^ square_bb(static_cast<Square>(b));
                break;
            }
        }
    }
    return table;
}

constexpr auto BETWEEN = make_between();

constexpr std::array<std::array<Bitboard, SQUARE_NB>, SQUARE_NB> make_line() {
    std::array<std::array<Bitboard, SQUARE_NB>, SQUARE_NB> table{};

    for (int a = 0; a < SQUARE_NB; ++a) {
        for (int b = 0; b < SQUARE_NB; ++b) {
            if (a == b) continue;

            for (int d = 0; d < 8; ++d) {
                if ((RAYS[d][a] & square_bb(static_cast<Square>(b))) == 0) continue;

                table[a][b] = RAYS[d][a] | RAYS[RAY_OPPOSITE[d]][a] |
                              square_bb(static_cast<Square>(a));
                break;
            }
        }
    }
    return table;
}

constexpr auto LINE = make_line();

// ---------------------------------------------------------------------------
// Sliding attacks
// ---------------------------------------------------------------------------

constexpr Bitboard ray_attacks(int direction, Square s, Bitboard occupied) noexcept {
    const Bitboard ray = RAYS[direction][static_cast<int>(s)];
    const Bitboard blockers = ray & occupied;

    if (blockers == 0) return ray;

    const Square nearest = RAY_SPECS[direction].towards_higher_squares
                               ? lsb(blockers)
                               : msb(blockers);

    // Everything strictly beyond the blocker is cut off; the blocker stays.
    return ray ^ RAYS[direction][static_cast<int>(nearest)];
}

// ---------------------------------------------------------------------------
// Magic bitboards
// ---------------------------------------------------------------------------

constexpr std::array<Bitboard, SQUARE_NB> BISHOP_MAGIC_NUMBERS = {
    0x40045002080b1010ULL, 0x805430ac0100a010ULL, 0x0012440042000000ULL, 0x0008060148108000ULL,
    0x0004042050028000ULL, 0x8011040242813004ULL, 0x0004190110500020ULL, 0x2091420201114000ULL,
    0x1880040444040404ULL, 0x1242021002108100ULL, 0x0001100400a02c00ULL, 0x03320c240080a200ULL,
    0x8680011041080040ULL, 0x008001010840024aULL, 0x0420060851080800ULL, 0x4014288201100228ULL,
    0x0204000809300400ULL, 0x0021428404040048ULL, 0xb408000400401604ULL, 0x2828004402480802ULL,
    0x4072002401210000ULL, 0x0003000280414000ULL, 0x0010808400849042ULL, 0x0102002100422200ULL,
    0x0020098010104100ULL, 0x0401210008682101ULL, 0x4000440028002400ULL, 0x8004840108012020ULL,
    0x800104002200210cULL, 0x000e088004100080ULL, 0x0205040001041140ULL, 0x0000408402008401ULL,
    0x080202c014200800ULL, 0x8028900800040880ULL, 0x1020203400080800ULL, 0x0080a40108040100ULL,
    0x0008020400141100ULL, 0x0400808100020100ULL, 0x0082008200040220ULL, 0x04020243040200a0ULL,
    0x8008080808006680ULL, 0x001101112010b042ULL, 0x009a002024004810ULL, 0x8206001148004400ULL,
    0x0000c0210a010101ULL, 0x0062a00410205100ULL, 0x868808010c000070ULL, 0x0028009100508200ULL,
    0x0a80842420841400ULL, 0x00010c00c4040000ULL, 0x0100002402082040ULL, 0x0022000884042210ULL,
    0x0026031002022900ULL, 0x0210c20408008000ULL, 0x004043a802048100ULL, 0x0010840800405400ULL,
    0x0000808410114408ULL, 0x060002420084a000ULL, 0x0004820b24060800ULL, 0x0000400018460802ULL,
    0x0081648a05150400ULL, 0x1200804084080080ULL, 0x5009080801242400ULL, 0x00600800d1004202ULL,
};

constexpr std::array<Bitboard, SQUARE_NB> ROOK_MAGIC_NUMBERS = {
    0xd080008040001020ULL, 0x0940100020004000ULL, 0x0080200010008008ULL, 0x4500100084600900ULL,
    0x2080040008008002ULL, 0x8180020004000180ULL, 0x2100008200040100ULL, 0x4200040880204201ULL,
    0x8800802040008000ULL, 0x1002802000400086ULL, 0x0086808020001000ULL, 0x4100800800100080ULL,
    0x0032800400824800ULL, 0x1a10800401020080ULL, 0x0048800100020080ULL, 0x043d00008a224100ULL,
    0x0200848000400020ULL, 0x52c0010041008020ULL, 0x0082410011022000ULL, 0x0010808010040802ULL,
    0x0044008004080080ULL, 0x020c808002000400ULL, 0x0262040001104802ULL, 0x1400020004004b95ULL,
    0x0080005040002001ULL, 0x0440400140201000ULL, 0x0001004100200010ULL, 0x04e8000880801000ULL,
    0x2108000404004020ULL, 0x4461000900040002ULL, 0x8120010400100288ULL, 0x2000005200048c05ULL,
    0x0040004889800220ULL, 0x5080804212002100ULL, 0x0400410017002000ULL, 0x0041801001801802ULL,
    0x4280040080800800ULL, 0x2000800400800200ULL, 0x0983904204000108ULL, 0x0000204102001c84ULL,
    0x6080004000828020ULL, 0x0080402010004000ULL, 0x6080200100410011ULL, 0x00091001008b0020ULL,
    0x0020e80100110004ULL, 0x1012008408820010ULL, 0x8209020004010100ULL, 0x020000a041020004ULL,
    0x0821008000244300ULL, 0x4000208104400300ULL, 0x1800200080100c80ULL, 0x1000100020090100ULL,
    0x0208041008010100ULL, 0x0084010002004040ULL, 0x0800081001020400ULL, 0x144008804c090a00ULL,
    0x2d00104108208001ULL, 0x2c10210010400083ULL, 0x0481000842200411ULL, 0x0401002010000409ULL,
    0x8002014820500402ULL, 0x000a000190040802ULL, 0x200088008201300cULL, 0x0000082040940102ULL,
};

constexpr std::size_t BISHOP_TABLE_SIZE = 5248;
constexpr std::size_t ROOK_TABLE_SIZE = 102400;

std::array<Bitboard, BISHOP_TABLE_SIZE> BISHOP_ATTACK_TABLE{};
std::array<Bitboard, ROOK_TABLE_SIZE> ROOK_ATTACK_TABLE{};

constexpr Bitboard bishop_relevant_mask(int sq) noexcept {
    constexpr Bitboard EDGES = FILE_A_BB | FILE_H_BB | RANK_1_BB | RANK_8_BB;
    return (RAYS[RAY_NE][sq] | RAYS[RAY_NW][sq] | RAYS[RAY_SE][sq] | RAYS[RAY_SW][sq]) &
           ~EDGES;
}

constexpr Bitboard rook_relevant_mask(int sq) noexcept {
    return (RAYS[RAY_N][sq] & ~RANK_8_BB) | (RAYS[RAY_S][sq] & ~RANK_1_BB) |
           (RAYS[RAY_E][sq] & ~FILE_H_BB) | (RAYS[RAY_W][sq] & ~FILE_A_BB);
}

struct MagicInitializer {
    MagicInitializer() noexcept {
        init_table(false, detail::BISHOP_MAGICS, BISHOP_ATTACK_TABLE.data(), BISHOP_TABLE_SIZE,
                   BISHOP_MAGIC_NUMBERS);
        init_table(true, detail::ROOK_MAGICS, ROOK_ATTACK_TABLE.data(), ROOK_TABLE_SIZE,
                   ROOK_MAGIC_NUMBERS);
    }

    static void init_table(bool is_rook, std::array<detail::MagicEntry, SQUARE_NB>& entries,
                           Bitboard* table, std::size_t capacity,
                           const std::array<Bitboard, SQUARE_NB>& magics) noexcept {
        std::size_t offset = 0;

        for (int sq = 0; sq < SQUARE_NB; ++sq) {
            const Square s = static_cast<Square>(sq);
            const Bitboard mask = is_rook ? rook_relevant_mask(sq) : bishop_relevant_mask(sq);
            const int bits = popcount(mask);
            const std::size_t size = std::size_t{1} << bits;
            assert(offset + size <= capacity);
            (void)capacity;

            detail::MagicEntry& entry = entries[static_cast<std::size_t>(sq)];
            entry.mask = mask;
            entry.magic = magics[static_cast<std::size_t>(sq)];
            entry.shift = 64 - bits;
            entry.attacks = table + offset;

            Bitboard subset = BB_EMPTY;
            do {
                const Bitboard ref =
                    is_rook ? rook_attacks_ref(s, subset) : bishop_attacks_ref(s, subset);
                const std::size_t idx =
                    static_cast<std::size_t>(((subset & mask) * entry.magic) >> entry.shift);
                table[offset + idx] = ref;
                subset = (subset - mask) & mask;
            } while (subset != BB_EMPTY);

            offset += size;
        }
        assert(offset == capacity);
    }
};

}  // namespace

namespace detail {
std::array<MagicEntry, SQUARE_NB> BISHOP_MAGICS{};
std::array<MagicEntry, SQUARE_NB> ROOK_MAGICS{};
}  // namespace detail

namespace {

const MagicInitializer MAGIC_INITIALIZER{};

}  // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

Bitboard pawn_attacks(Color c, Square s) noexcept {
    assert(is_ok(c) && is_ok(s));
    return PAWN_ATTACKS[static_cast<int>(c)][static_cast<int>(s)];
}

Bitboard pawn_attacks(Color c, Bitboard pawns) noexcept {
    if (c == Color::White) {
        return ((pawns << 7) & ~FILE_H_BB) | ((pawns << 9) & ~FILE_A_BB);
    }
    return ((pawns >> 7) & ~FILE_A_BB) | ((pawns >> 9) & ~FILE_H_BB);
}

Bitboard knight_attacks(Square s) noexcept {
    return KNIGHT_ATTACKS[static_cast<int>(s)];
}

Bitboard king_attacks(Square s) noexcept {
    return KING_ATTACKS[static_cast<int>(s)];
}

Bitboard bishop_attacks_ref(Square s, Bitboard occupied) noexcept {
    return ray_attacks(RAY_NE, s, occupied) | ray_attacks(RAY_NW, s, occupied) |
           ray_attacks(RAY_SE, s, occupied) | ray_attacks(RAY_SW, s, occupied);
}

Bitboard rook_attacks_ref(Square s, Bitboard occupied) noexcept {
    return ray_attacks(RAY_N, s, occupied) | ray_attacks(RAY_S, s, occupied) |
           ray_attacks(RAY_E, s, occupied) | ray_attacks(RAY_W, s, occupied);
}

Bitboard attacks_bb(PieceType pt, Square s, Bitboard occupied) noexcept {
    switch (pt) {
        case PieceType::Knight: return knight_attacks(s);
        case PieceType::Bishop: return bishop_attacks(s, occupied);
        case PieceType::Rook:   return rook_attacks(s, occupied);
        case PieceType::Queen:  return queen_attacks(s, occupied);
        case PieceType::King:   return king_attacks(s);
        case PieceType::Pawn:
        case PieceType::None:   break;
    }
    return BB_EMPTY;
}

Bitboard between_bb(Square a, Square b) noexcept {
    return BETWEEN[static_cast<int>(a)][static_cast<int>(b)];
}

Bitboard line_bb(Square a, Square b) noexcept {
    return LINE[static_cast<int>(a)][static_cast<int>(b)];
}

bool aligned(Square a, Square b, Square c) noexcept {
    return (line_bb(a, b) & square_bb(c)) != 0;
}

std::string bitboard_to_string(Bitboard b) {
    std::string out;
    out.reserve(8 * 18 + 18);

    for (int r = 7; r >= 0; --r) {
        out += rank_char(static_cast<Rank>(r));
        out += ' ';
        for (int f = 0; f < 8; ++f) {
            out += ((b >> (r * 8 + f)) & 1u) != 0 ? 'X' : '.';
            out += ' ';
        }
        out += '\n';
    }
    out += "  a b c d e f g h\n";
    return out;
}

}  // namespace uc
