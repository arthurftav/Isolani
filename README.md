# Isolani Chess Engine

<p align="center">
  <img src="assets/isolani.png" alt="Isolani logo" width="180">
</p>

**Isolani 2.5** is a from-scratch chess engine written in C++20. It implements the Universal Chess Interface (UCI) protocol and can be used with compatible chess GUIs.

The name comes from the **isolani**, an isolated queen's pawn. The project prioritizes correct chess rules, reproducible search behavior, readable code, and a modern NNUE evaluation mode while retaining a classical evaluation fallback.

## Features

### Position representation and chess rules

- 64-bit bitboards
- Magic Bitboards for sliding-piece attacks
- Legal move generation
- Castling, en passant, promotions, and move make/unmake
- FEN parsing and validation
- Incremental Zobrist hashing
- Repetition and 50-move draw detection
- Incremental NNUE accumulator updates

### Search

- Iterative deepening
- Fail-soft negamax with alpha-beta pruning
- Principal Variation Search
- Aspiration windows
- Quiescence search
- Transposition table
- Mate-distance pruning
- Reverse futility pruning
- Null-move pruning
- Late Move Reductions
- Futility pruning
- Razoring
- Threaded UCI search for responsive `stop` and `quit` commands

### Move ordering

- Transposition-table move
- MVV-LVA captures with SEE information
- Killer moves
- History heuristic
- Countermove heuristic

### Evaluation

- Optional NNUE evaluation
- `(768 -> 256)x2 -> 1` network architecture
- `int16_t` quantized weights
- AVX2-accelerated inference when the compiler and CPU support it
- Tapered classical evaluation fallback
- Material and piece-square tables
- Bishop pair
- Pawn structure
- Piece mobility
- Rook activity
- King safety
- Passed-pawn and rook endgame terms

### Opening books

- Native loading of Polyglot `.bin` opening books
- Weighted selection among legal book moves
- Optional automatic enabling when `BookFile` is set

Isolani does not include an opening book.

## Requirements

- CMake 3.20 or newer
- A C++20 compiler: GCC, Clang, Apple Clang, or MSVC
- A CMake-supported build system
- A system threads library

Isolani has no external C++ library dependencies. The optional `bullet/` directory contains a separate Rust-based NNUE training toolkit and is not required to build or run the engine.

## Building

### Linux and macOS

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The executable is created at `build/isolani`.

### Windows with PowerShell

Using Visual Studio or Visual Studio Build Tools:

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

With Visual Studio, the executable is usually at `build\Release\isolani.exe`. With a single-configuration generator such as MinGW Makefiles or Ninja, it is at `build\isolani.exe`.

The Windows resource file is included automatically, and static MinGW builds link the C++ runtime and GCC runtime statically.

## Running

Start Isolani in UCI mode with no arguments or explicitly:

```sh
./build/isolani
./build/isolani uci
```

On Windows, use the path to `isolani.exe`.

For GUI use, add the executable as a UCI engine. The engine supports:

- `uci` — identify the engine and advertise options
- `isready` — report readiness
- `ucinewgame` — clear game-specific search state
- `position` — set `startpos` or a FEN, optionally followed by `moves`
- `go` — start a search
- `stop` — stop the current search
- `quit` — stop any search and exit

## UCI options

| Option | Default | Description |
| --- | ---: | --- |
| `Hash` | 128 MB | Transposition-table size. Accepted values range from 1 to 2048 MB. |
| `OwnBook` | false | Enables opening-book move selection. |
| `BookFile` | empty | Loads a Polyglot `.bin` opening book and enables `OwnBook`. Setting it to an empty string unloads the book and disables `OwnBook`. |
| `UseNNUE` | true | Enables NNUE evaluation when a network is loaded. |
| `EvalFile` | empty | Loads an Isolani `.nnue` network. An empty value unloads the network and restores the classical fallback. |

An NNUE network is a binary file containing the `ISOLANI_NNUE_V1` header followed by the `Network` structure used by this build. If no network is loaded, Isolani automatically uses the classical tapered evaluation.

## Supported `go` commands

Isolani supports:

- `go depth <plies>` — fixed-depth search
- `go nodes <count>` — node-limited search
- `go movetime <milliseconds>` — fixed-time search
- `go wtime <milliseconds> btime <milliseconds> winc <milliseconds> binc <milliseconds> movestogo <moves>` — clock search
- `go infinite` — search until `stop`

The following UCI fields are accepted for compatibility but do not restrict the search: `ponder`, `searchmoves`, and `mate`.

Isolani does not advertise support for MultiPV or ponder mode.

## Command-line tools

The executable also provides diagnostics and analysis commands. FEN arguments may be written as separate words after the numeric argument.

```sh
./build/isolani help
./build/isolani perft 5
./build/isolani divide 4
./build/isolani suite
./build/isolani bench
./build/isolani eval
./build/isolani search 12
./build/isolani movetime 1000
```

- `perft <depth> [fen]` counts reachable positions and reports time and nodes per second.
- `divide <depth> [fen]` reports perft nodes for each root move.
- `suite [depth]` checks six standard positions against known perft counts.
- `bench [depth]` runs four benchmark positions and reports aggregate nodes per second.
- `eval [fen]` prints the side-to-move and white-relative static evaluations.
- `search <depth> [fen]` runs a fixed-depth iterative search.
- `movetime <milliseconds> [fen]` runs a time-limited search.

Examples:

```sh
./build/isolani eval "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
./build/isolani search 10 "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
```

## Testing

The test suite covers board representation, move generation, perft, Zobrist hashing, search, NNUE loading and evaluation, UCI behavior, and Polyglot opening books.

Run all tests with:

```sh
ctest --test-dir build --output-on-failure
```

Run the quick suite, excluding the labeled deep perft test:

```sh
ctest --test-dir build -LE full --output-on-failure
```

Run only the deep perft test:

```sh
ctest --test-dir build -L full --output-on-failure
```

The deep perft test validates approximately 40 million nodes and has a longer timeout.

On Windows with a Visual Studio generator, add `-C Release` to the CTest commands.

## Project layout

| Path | Purpose |
| --- | --- |
| `CMakeLists.txt` | C++20 build, executable, libraries, AVX2 detection, and test targets |
| `src/` | Engine implementation, NNUE evaluation, UCI front end, and CLI entry point |
| `tests/` | Automated board, perft, search, NNUE, UCI, Zobrist, and book tests |
| `assets/` | Application icon, PNG logo, and Windows resource file |
| `docs/` | Project web page |
| `bullet/` | Separate optional Rust NNUE training toolkit |

## Contributing

Contributions are welcome. For a focused change:

1. Preserve C++20 compatibility.
2. Preserve chess-rule correctness.
3. Add or update tests for meaningful behavior changes.
4. Run the quick test suite before submitting.
5. Keep changes small and explain the motivation clearly.
