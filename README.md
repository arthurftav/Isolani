# Ultrachess 2.0

Ultrachess is a UCI-compliant chess engine written from scratch in C++20. It features a 64-bit bitboard representation, magic bitboard move generation, a fail-soft Principal Variation Search (PVS) with selective pruning, and a tapered hand-crafted evaluation function.

Architecture & Technical Overview


Board Representation & Move Generation

• Bitboards: 64-bit board representation with precomputed compile-time attack tables and Magic Bitboards for O(1) sliding piece attacks.
• State Management: Copy-make reversible state stack (StateInfo) for make_move, unmake_move, and make_null_move with incremental 64-bit Zobrist key updates.
• Rule Compliance: Complete support for castling rights, en passant, promotions, 50-move rule, and threefold repetition detection.
• Verification: Move generation is validated against 1.45+ billion nodes across standard perft benchmarks (~23.5 Mnps single-threaded on modern x86_64).

Search

• Framework: Iterative deepening with aspiration windows and fail-soft Negamax PVS.
• Pruning & Reductions:
	• Adaptive Null Move Pruning (NMP) with zugzwang verification
	• Logarithmic Late Move Reductions (LMR)
	• Reverse Futility Pruning (static null move) and Futility Pruning
	• Razoring and check extensions
• Quiescence Search: Capture and promotion resolution filtered via Static Exchange Evaluation (SEE).
• Move Ordering: Transposition table move, MVV-LVA + SEE good captures, promotions, killer moves, countermove heuristic, history gravity, and losing captures.
• Transposition Table: Lockless-ready 64-byte cache-aligned clusters storing 64-bit keys, depth-preferred replacement, and ply-adjusted mate scores.

Evaluation

• Tapered Evaluation: Smooth phase interpolation between middlegame and endgame weights.
• Positional Terms: Piece-square tables, bishop pair, tempo bonus, central space control, safe piece mobility, and rooks on open/semi-open files and the 7th rank.
• King Safety: Pawn shield integrity, open/semi-open files adjacent to the king, and quadratic king-zone attacker scaling.
• Pawn Structure & Endgames: Isolated, doubled, and passed pawns (including connected/supported passed pawns), Tarrasch rule (rook placement behind passed pawns), and king-to-passed-pawn proximity.

UCI & Opening Book

• Standard UCI protocol implementation supporting Hash configuration (1–2048 MB), time controls (wtime, btime, winc, binc, movestogo, movetime, nodes, depth, infinite), currmove reporting, and hashfull telemetry.
• Native Polyglot (.bin) opening book lookup via OwnBook and BookFile UCI options.

Building


Prerequisites

• C++20 compatible compiler (GCC 13+, Clang 16+, or MSVC)
• CMake 3.20+

Compilation & Testing

bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
Use o código com cuidado.
To build a standalone static binary on Windows using MinGW-w64:
bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXE_LINKER_FLAGS="-static"
cmake --build build -j
Use o código com cuidado.

Usage


Graphical User Interfaces

Run ultrachess without arguments to start the UCI loop, then register the executable in any UCI-compatible GUI (such as Cute Chess, BanksiaGUI, Arena, or En Croissant).

UCI Option	Type	Default	Description
Hash
	spin	128	Transposition table size in megabytes (1 to 2048).
OwnBook
	check	false	Enable internal Polyglot opening book lookup.
BookFile
	string	""	Path to a Polyglot .bin opening book file.


Command-Line Diagnostics

bash
ultrachess perft <depth> [fen]    # Run perft node count from startpos or FEN
ultrachess divide <depth> [fen]   # Run perft divide per root move
ultrachess suite [depth]          # Execute standard perft validation suite
ultrachess bench [depth]          # Run engine speed benchmark
ultrachess search <depth> [fen]   # Search a position to a fixed depth
ultrachess eval [fen]             # Print static evaluation in centipawns
Use o código com cuidado.

Project Structure

text
src/
  bitboard.hpp / .cpp    Bitboard primitives and magic attack tables
  board.hpp / .cpp       Board state, FEN parser, make/unmake, SEE
  book.hpp / .cpp        Polyglot opening book reader
  eval.hpp / .cpp        Static tapered evaluation
  main.cpp               Entry point and CLI diagnostic commands
  movegen.hpp / .cpp     Legal and pseudo-legal move generation
  perft.hpp / .cpp       Perft and divide utilities
  search.hpp / .cpp      PVS alpha-beta search and quiescence
  timeman.hpp / .cpp     Time management
  tt.hpp / .cpp          Clustered transposition table
  types.hpp              Core types, squares, pieces, and 16-bit move encoding
  uci.hpp / .cpp         UCI protocol loop
  zobrist.hpp / .cpp     Compile-time Zobrist hashing
tests/                   Unit and integration test suites (CTest)
Use o código com cuidado.

License

This project is licensed under the MIT License. See LICENSE for details.
