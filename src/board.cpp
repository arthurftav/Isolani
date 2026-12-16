#include "board.hpp"

#include "zobrist.hpp"

#include <cassert>
#include <charconv>
#include <system_error>
#include <utility>

namespace uc {
namespace {

constexpr std::array<int, PIECE_TYPE_NB> SEE_VALUE = {0, 100, 320, 330, 500, 900, 20000};

bool parse_int(std::string_view text, int& value) noexcept {
    if (text.empty()) return false;

    const char* first = text.data();
    const char* last = text.data() + text.size();
    const auto result = std::from_chars(first, last, value);

    return result.ec == std::errc{} && result.ptr == last;
}

}  // namespace

// ---------------------------------------------------------------------------
// Construction / reset
// ---------------------------------------------------------------------------

Board::Board() noexcept {
    // A perft line pushes one state per ply.  Reserving keeps the hot path free
    // of reallocations while the vector can still grow for deeper searches.
    history_.reserve(MAX_PLY);
    acc_stack_.reserve(MAX_PLY + 8);
    acc_generations_.reserve(MAX_PLY + 8);
    clear();
}

void Board::clear() {
    by_type_.fill(BB_EMPTY);
    by_color_.fill(BB_EMPTY);
    board_.fill(Piece::None);

    side_ = Color::White;
    castling_ = CastlingRights::None;
    ep_ = Square::None;
    halfmove_ = 0;
    fullmove_ = 1;
    key_ = 0;

    history_.clear();
    acc_ply_ = 0;
    if (acc_stack_.empty()) {
        acc_stack_.emplace_back();
    } else {
        acc_stack_.resize(1);
    }
    acc_generations_.clear();
    acc_generations_.push_back(0);
    nnue::refresh_accumulator(*this, acc_stack_[0]);
    acc_generations_[0] = nnue::network_generation();
}

// ---------------------------------------------------------------------------
// Zobrist
// ---------------------------------------------------------------------------

void Board::xor_state_key() noexcept {
    // castling(0) is 0, so no special case is needed for "no rights left".
    key_ ^= zobrist::castling(static_cast<int>(castling_));
    if (ep_ != Square::None) key_ ^= zobrist::en_passant(file_of(ep_));
    if (side_ == Color::Black) key_ ^= zobrist::side();
}

// ---------------------------------------------------------------------------
// Piece bookkeeping
// ---------------------------------------------------------------------------

void Board::add_piece(Piece p, Square s) {
    assert(p != Piece::None);
    assert(board_[static_cast<int>(s)] == Piece::None);

    const Bitboard b = square_bb(s);
    board_[static_cast<int>(s)] = p;
    by_type_[static_cast<int>(type_of(p))] |= b;
    by_color_[static_cast<int>(color_of(p))] |= b;
}

void Board::remove_piece(Square s) {
    const Piece p = board_[static_cast<int>(s)];
    assert(p != Piece::None);

    // Defensive: never index by_type_/by_color_ with a "no piece" value, even
    // with assertions compiled out.  Reaching this point is a bug either way.
    if (p == Piece::None) return;

    const Bitboard b = square_bb(s);
    board_[static_cast<int>(s)] = Piece::None;
    by_type_[static_cast<int>(type_of(p))] &= ~b;
    by_color_[static_cast<int>(color_of(p))] &= ~b;
}

// ---------------------------------------------------------------------------
// FEN
// ---------------------------------------------------------------------------

bool Board::set_fen(std::string_view fen) {
    // Parse into a scratch board so that a malformed FEN leaves `*this` intact.
    Board parsed;
    if (!parsed.parse_fen(fen)) return false;

    *this = std::move(parsed);
    return true;
}

bool Board::parse_fen(std::string_view fen) {
    clear();

    // --- tokenise --------------------------------------------------------
    std::string_view field[6];
    int count = 0;
    std::size_t pos = 0;

    while (pos < fen.size() && count < 6) {
        while (pos < fen.size() && fen[pos] == ' ') ++pos;
        if (pos == fen.size()) break;

        const std::size_t start = pos;
        while (pos < fen.size() && fen[pos] != ' ') ++pos;
        field[count++] = fen.substr(start, pos - start);
    }

    while (pos < fen.size() && fen[pos] == ' ') ++pos;
    if (pos != fen.size()) return false;  // more than six fields
    if (count < 4) return false;

    // --- 1. piece placement ----------------------------------------------
    int rank = 7;
    int file = 0;

    for (const char c : field[0]) {
        if (c == '/') {
            if (file != 8) return false;
            if (--rank < 0) return false;
            file = 0;
        } else if (c >= '1' && c <= '8') {
            file += c - '0';
            if (file > 8) return false;
        } else {
            const PieceType pt = piece_type_from_char(c);
            if (pt == PieceType::None || file >= 8) return false;
            if (pt == PieceType::Pawn && (rank == 0 || rank == 7)) return false;

            const bool white = c >= 'A' && c <= 'Z';
            add_piece(make_piece(white ? Color::White : Color::Black, pt),
                      make_square(static_cast<File>(file), static_cast<Rank>(rank)));
            ++file;
        }
    }
    if (rank != 0 || file != 8) return false;

    // --- 2. side to move --------------------------------------------------
    if (field[1].size() != 1) return false;
    if (field[1][0] == 'w') {
        side_ = Color::White;
    } else if (field[1][0] == 'b') {
        side_ = Color::Black;
    } else {
        return false;
    }

    // --- 3. castling rights -----------------------------------------------
    if (field[2] != "-") {
        if (field[2].empty() || field[2].size() > 4) return false;

        castling_ = CastlingRights::None;
        for (const char c : field[2]) {
            switch (c) {
                case 'K': castling_ |= CastlingRights::WhiteKingSide; break;
                case 'Q': castling_ |= CastlingRights::WhiteQueenSide; break;
                case 'k': castling_ |= CastlingRights::BlackKingSide; break;
                case 'q': castling_ |= CastlingRights::BlackQueenSide; break;
                default: return false;
            }
        }
    }

    // --- 4. en passant square ---------------------------------------------
    if (field[3] != "-") {
        const Square sq = parse_square(field[3]);
        if (sq == Square::None) return false;
        if (piece_on(sq) != Piece::None) return false;

        ep_ = sq;
    }

    // --- 5/6. clocks -------------------------------------------------------
    if (count >= 5) {
        int value = 0;
        if (!parse_int(field[4], value) || value < 0) return false;
        halfmove_ = value;
    }

    if (count >= 6) {
        int value = 0;
        if (!parse_int(field[5], value) || value < 1) return false;
        fullmove_ = value;
    }

    // --- consistency checks ------------------------------------------------
    if (popcount(pieces(Color::White, PieceType::King)) != 1) return false;
    if (popcount(pieces(Color::Black, PieceType::King)) != 1) return false;

    // A castling right is only meaningful with the king and rook still home.
    if (has(castling_, CastlingRights::WhiteKingSide) &&
        !(piece_on(Square::E1) == Piece::WhiteKing && piece_on(Square::H1) == Piece::WhiteRook)) {
        return false;
    }
    if (has(castling_, CastlingRights::WhiteQueenSide) &&
        !(piece_on(Square::E1) == Piece::WhiteKing && piece_on(Square::A1) == Piece::WhiteRook)) {
        return false;
    }
    if (has(castling_, CastlingRights::BlackKingSide) &&
        !(piece_on(Square::E8) == Piece::BlackKing && piece_on(Square::H8) == Piece::BlackRook)) {
        return false;
    }
    if (has(castling_, CastlingRights::BlackQueenSide) &&
        !(piece_on(Square::E8) == Piece::BlackKing && piece_on(Square::A8) == Piece::BlackRook)) {
        return false;
    }

    // The en passant square sits behind the pawn that just double-pushed, so it
    // is on rank 6 when White is to move and rank 3 when Black is.
    if (ep_ != Square::None) {
        const int ep_index = static_cast<int>(ep_);
        const Rank ep_rank = rank_of(ep_);

        if (ep_rank == Rank::R6) {
            if (side_ != Color::White) return false;
            if (piece_on(static_cast<Square>(ep_index - 8)) != Piece::BlackPawn) return false;
        } else if (ep_rank == Rank::R3) {
            if (side_ != Color::Black) return false;
            if (piece_on(static_cast<Square>(ep_index + 8)) != Piece::WhitePawn) return false;
        } else {
            return false;
        }
    }

    key_ = zobrist::compute_key(*this);
    nnue::refresh_accumulator(*this, acc_stack_[0]);
    acc_generations_[0] = nnue::network_generation();
    return true;
}

std::string Board::get_fen() const {
    std::string out;
    out.reserve(90);

    // --- piece placement --------------------------------------------------
    for (int rank = 7; rank >= 0; --rank) {
        int empty = 0;

        for (int file = 0; file < 8; ++file) {
            const Piece p = board_[rank * 8 + file];
            if (p == Piece::None) {
                ++empty;
                continue;
            }

            if (empty != 0) {
                out += static_cast<char>('0' + empty);
                empty = 0;
            }

            char c = piece_type_char(type_of(p));
            if (color_of(p) == Color::White) c = static_cast<char>(c - 'a' + 'A');
            out += c;
        }

        if (empty != 0) out += static_cast<char>('0' + empty);
        if (rank != 0) out += '/';
    }

    // --- side to move -----------------------------------------------------
    out += side_ == Color::White ? " w " : " b ";

    // --- castling ---------------------------------------------------------
    if (castling_ == CastlingRights::None) {
        out += '-';
    } else {
        if (has(castling_, CastlingRights::WhiteKingSide)) out += 'K';
        if (has(castling_, CastlingRights::WhiteQueenSide)) out += 'Q';
        if (has(castling_, CastlingRights::BlackKingSide)) out += 'k';
        if (has(castling_, CastlingRights::BlackQueenSide)) out += 'q';
    }

    // --- en passant -------------------------------------------------------
    out += ' ';
    if (ep_ == Square::None) {
        out += '-';
    } else {
        out += square_name(ep_);
    }

    // --- clocks -----------------------------------------------------------
    out += ' ';
    out += std::to_string(halfmove_);
    out += ' ';
    out += std::to_string(fullmove_);

    return out;
}

void Board::ensure_accumulator_current() const noexcept {
    const std::uint64_t current_generation = nnue::network_generation();
    const std::size_t current_acc = static_cast<std::size_t>(acc_ply_);
    if (acc_generations_[current_acc] != current_generation) {
        nnue::refresh_accumulator(*this, acc_stack_[current_acc]);
        acc_generations_[current_acc] = current_generation;
    }
}

const nnue::Accumulator& Board::current_accumulator() const noexcept {
    ensure_accumulator_current();
    return acc_stack_[static_cast<std::size_t>(acc_ply_)];
}

// ---------------------------------------------------------------------------
// Attacks
// ---------------------------------------------------------------------------

bool Board::is_square_attacked(Square s, Color by) const {
    assert(is_ok(by) && is_ok(s));

    // Pawn attacks are symmetric under a half turn: the squares a `by` pawn
    // attacks `s` from are the squares an enemy pawn standing on `s` attacks.
    if ((pawn_attacks(~by, s) & pieces(by, PieceType::Pawn)) != 0) return true;
    if ((knight_attacks(s) & pieces(by, PieceType::Knight)) != 0) return true;
    if ((king_attacks(s) & pieces(by, PieceType::King)) != 0) return true;

    const Bitboard occ = occupancy();
    const Bitboard queens = pieces(by, PieceType::Queen);

    if ((bishop_attacks(s, occ) & (pieces(by, PieceType::Bishop) | queens)) != 0) return true;
    if ((rook_attacks(s, occ) & (pieces(by, PieceType::Rook) | queens)) != 0) return true;

    return false;
}

// ---------------------------------------------------------------------------
// make / unmake
// ---------------------------------------------------------------------------

void Board::make_move(Move m) {
    assert(m.is_ok());

    const Square from = m.from();
    const Square to = m.to();
    const Color us = side_;
    const Color them = ~us;

    const Piece moving = board_[static_cast<int>(from)];
    assert(moving != Piece::None);
    assert(color_of(moving) == us);

    const PieceType moving_type = type_of(moving);
    const Piece placed = m.is_promotion() ? make_piece(us, m.promotion_type()) : moving;

    // En passant is the only capture whose victim is not on the destination.
    const Piece captured = m.is_en_passant() ? make_piece(them, PieceType::Pawn)
                                             : board_[static_cast<int>(to)];
    const Square captured_square =
        m.is_en_passant()
            ? static_cast<Square>(static_cast<int>(to) + (us == Color::White ? -8 : 8))
            : to;

    ensure_accumulator_current();
    const std::size_t next_acc = static_cast<std::size_t>(acc_ply_ + 1);
    if (acc_stack_.size() <= next_acc) acc_stack_.resize(next_acc + 1);
    if (acc_generations_.size() <= next_acc) acc_generations_.resize(next_acc + 1);
    acc_stack_[next_acc] = acc_stack_[static_cast<std::size_t>(acc_ply_)];
    acc_generations_[next_acc] = acc_generations_[static_cast<std::size_t>(acc_ply_)];
    ++acc_ply_;

    if (nnue::is_loaded()) {
        nnue::Accumulator& accumulator = acc_stack_[static_cast<std::size_t>(acc_ply_)];
        nnue::update_feature_sub(accumulator, us, moving_type, from);
        nnue::update_feature_add(accumulator, us,
                                 m.is_promotion() ? m.promotion_type() : moving_type, to);
        if (captured != Piece::None) {
            nnue::update_feature_sub(accumulator, them, type_of(captured), captured_square);
        }
        if (m.is_castling()) {
            const bool king_side = to > from;
            const Square rook_from =
                static_cast<Square>(static_cast<int>(to) + (king_side ? 1 : -2));
            const Square rook_to =
                static_cast<Square>(static_cast<int>(to) + (king_side ? -1 : 1));
            nnue::update_feature_sub(accumulator, us, PieceType::Rook, rook_from);
            nnue::update_feature_add(accumulator, us, PieceType::Rook, rook_to);
        }
    }

    history_.push_back(StateInfo{castling_, ep_, captured, halfmove_, fullmove_});

    // --- Zobrist: drop the old position-level key and the departing pieces ---
    xor_state_key();
    key_ ^= zobrist::piece(moving, from);
    if (captured != Piece::None) key_ ^= zobrist::piece(captured, captured_square);

    // Remove the captured piece first, so that `to` is free for the mover.
    if (captured != Piece::None) remove_piece(captured_square);

    remove_piece(from);
    add_piece(placed, to);
    key_ ^= zobrist::piece(placed, to);

    // Castling: the king has already moved, now bring the rook over.
    if (m.is_castling()) {
        const bool king_side = to > from;
        const Square rook_from =
            static_cast<Square>(static_cast<int>(to) + (king_side ? 1 : -2));
        const Square rook_to =
            static_cast<Square>(static_cast<int>(to) + (king_side ? -1 : 1));

        const Piece rook = make_piece(us, PieceType::Rook);
        remove_piece(rook_from);
        add_piece(rook, rook_to);
        key_ ^= zobrist::piece(rook, rook_from) ^ zobrist::piece(rook, rook_to);
    }

    // A move from or to a critical square loses the matching castling right:
    // this covers the king moving, a rook moving and a rook being captured.
    castling_ = castling_ & ~castling_mask(from) & ~castling_mask(to);

    // Only a double pawn push creates an en passant target; note that it is set
    // even when no enemy pawn can actually capture, so that FENs round trip.
    ep_ = (moving_type == PieceType::Pawn && m.is_double_push())
              ? static_cast<Square>((static_cast<int>(from) + static_cast<int>(to)) / 2)
              : Square::None;

    // The fifty move counter restarts on a capture or a pawn move.
    halfmove_ = (moving_type == PieceType::Pawn || captured != Piece::None) ? 0 : halfmove_ + 1;

    if (us == Color::Black) ++fullmove_;

    side_ = them;

    // --- Zobrist: add the new position-level key -----------------------------
    xor_state_key();
}

void Board::unmake_move(Move m) {
    assert(!history_.empty());
    assert(acc_ply_ > 0);

    const StateInfo st = history_.back();
    history_.pop_back();
    --acc_ply_;

    const Square from = m.from();
    const Square to = m.to();

    // The side that made the move is the opposite of the side to move now.
    const Color us = ~side_;

    // --- Zobrist: drop the post-move position-level key ----------------------
    // (side_ is still the post-move side here, which is what must be removed.)
    xor_state_key();

    side_ = us;
    const Color them = ~us;

    // Undo castling first: move the rook back, the king is handled below.
    if (m.is_castling()) {
        const bool king_side = to > from;
        const Square rook_from =
            static_cast<Square>(static_cast<int>(to) + (king_side ? 1 : -2));
        const Square rook_to =
            static_cast<Square>(static_cast<int>(to) + (king_side ? -1 : 1));

        const Piece rook = make_piece(us, PieceType::Rook);
        remove_piece(rook_to);
        add_piece(rook, rook_from);
        key_ ^= zobrist::piece(rook, rook_to) ^ zobrist::piece(rook, rook_from);
    }

    const Piece moved = board_[static_cast<int>(to)];
    assert(moved != Piece::None);

    // A promoted piece goes back to the pawn it used to be.
    const PieceType placed_type = m.is_promotion() ? PieceType::Pawn : type_of(moved);
    const Piece restored = make_piece(us, placed_type);

    key_ ^= zobrist::piece(moved, to);

    remove_piece(to);
    add_piece(restored, from);
    key_ ^= zobrist::piece(restored, from);

    if (m.is_en_passant()) {
        const Square victim =
            static_cast<Square>(static_cast<int>(to) + (us == Color::White ? -8 : 8));
        const Piece recovered = make_piece(them, PieceType::Pawn);
        add_piece(recovered, victim);
        key_ ^= zobrist::piece(recovered, victim);
    } else if (st.captured != Piece::None) {
        add_piece(st.captured, to);
        key_ ^= zobrist::piece(st.captured, to);
    }

    castling_ = st.castling;
    ep_ = st.ep_square;
    halfmove_ = st.halfmove_clock;
    fullmove_ = st.fullmove_number;

    // --- Zobrist: restore the pre-move position-level key --------------------
    xor_state_key();
}

void Board::make_null_move() {
    ensure_accumulator_current();
    const std::size_t next_acc = static_cast<std::size_t>(acc_ply_ + 1);
    if (acc_stack_.size() <= next_acc) acc_stack_.resize(next_acc + 1);
    if (acc_generations_.size() <= next_acc) acc_generations_.resize(next_acc + 1);
    acc_stack_[next_acc] = acc_stack_[static_cast<std::size_t>(acc_ply_)];
    acc_generations_[next_acc] = acc_generations_[static_cast<std::size_t>(acc_ply_)];
    ++acc_ply_;

    history_.push_back(StateInfo{castling_, ep_, Piece::None, halfmove_, fullmove_});

    if (ep_ != Square::None) {
        key_ ^= zobrist::en_passant(file_of(ep_));
        ep_ = Square::None;
    }

    key_ ^= zobrist::side();
    side_ = ~side_;
    halfmove_ = 0;
    if (side_ == Color::White) ++fullmove_;
}

void Board::unmake_null_move() {
    assert(!history_.empty());
    assert(acc_ply_ > 0);

    const StateInfo st = history_.back();
    history_.pop_back();
    --acc_ply_;

    if (st.ep_square != Square::None) {
        key_ ^= zobrist::en_passant(file_of(st.ep_square));
    }

    key_ ^= zobrist::side();
    side_ = ~side_;
    ep_ = st.ep_square;
    halfmove_ = st.halfmove_clock;
    fullmove_ = st.fullmove_number;
}

bool Board::see_ge(Move m, int threshold) const noexcept {
    assert(m.is_ok());

    if (m.is_castling()) return 0 >= threshold;

    const Square from = m.from();
    const Square to = m.to();
    const Color us = side_;
    const Piece moving = board_[static_cast<int>(from)];
    assert(moving != Piece::None);

    const PieceType moving_type = type_of(moving);
    const PieceType placed_type = m.is_promotion() ? m.promotion_type() : moving_type;

    PieceType captured_type = PieceType::None;
    if (m.is_en_passant()) {
        captured_type = PieceType::Pawn;
    } else if (board_[static_cast<int>(to)] != Piece::None) {
        captured_type = type_of(board_[static_cast<int>(to)]);
    }

    int swap = SEE_VALUE[static_cast<int>(captured_type)] - threshold;
    if (m.is_promotion()) {
        swap += SEE_VALUE[static_cast<int>(placed_type)] -
                SEE_VALUE[static_cast<int>(PieceType::Pawn)];
    }

    if (swap < 0) return false;

    swap = SEE_VALUE[static_cast<int>(placed_type)] - swap;
    if (swap <= 0) return true;

    Bitboard occ = (occupancy() ^ square_bb(from)) | square_bb(to);
    if (m.is_en_passant()) {
        const Square ep_victim =
            static_cast<Square>(static_cast<int>(to) + (us == Color::White ? -8 : 8));
        occ ^= square_bb(ep_victim);
    }

    const Bitboard diag_sliders = pieces(PieceType::Bishop) | pieces(PieceType::Queen);
    const Bitboard ortho_sliders = pieces(PieceType::Rook) | pieces(PieceType::Queen);

    Bitboard attackers =
        ((pawn_attacks(Color::Black, to) & pieces(Color::White, PieceType::Pawn)) |
         (pawn_attacks(Color::White, to) & pieces(Color::Black, PieceType::Pawn)) |
         (knight_attacks(to) & pieces(PieceType::Knight)) |
         (king_attacks(to) & pieces(PieceType::King)) |
         (bishop_attacks(to, occ) & diag_sliders) |
         (rook_attacks(to, occ) & ortho_sliders)) &
        occ;

    int res = 1;
    Color stm = us;

    while (true) {
        stm = ~stm;
        attackers &= occ;

        const Bitboard stm_attackers = attackers & pieces(stm);
        if (stm_attackers == 0) break;

        PieceType pt = PieceType::Pawn;
        Bitboard bb = BB_EMPTY;
        for (int type = static_cast<int>(PieceType::Pawn);
             type <= static_cast<int>(PieceType::King); ++type) {
            pt = static_cast<PieceType>(type);
            bb = stm_attackers & pieces(pt);
            if (bb != 0) break;
        }

        res ^= 1;
        swap = SEE_VALUE[static_cast<int>(pt)] - swap;
        if (swap < res) break;

        occ ^= square_bb(lsb(bb));

        if (pt == PieceType::Pawn || pt == PieceType::Bishop || pt == PieceType::Queen) {
            attackers |= bishop_attacks(to, occ) & diag_sliders;
        }
        if (pt == PieceType::Rook || pt == PieceType::Queen) {
            attackers |= rook_attacks(to, occ) & ortho_sliders;
        }
    }

    return res != 0;
}

}  // namespace uc
