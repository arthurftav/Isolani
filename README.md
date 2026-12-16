# Isolani Chess Engine

<p align="center">
  <img src="assets/isolani.png" alt="Isolani logo" width="180">
</p>

**Isolani 2.0** is a from-scratch chess engine written in modern C++20. It implements the Universal Chess Interface (UCI) protocol, so it can run in popular chess GUIs as a regular chess engine.

The name comes from the **isolated queen's pawn**, or *isolani*. This project focuses on correct chess rules, repeatable search behavior, and a small, readable codebase. It does not publish an Elo rating or make claims about competitive playing strength.

## Why use Isolani?

- Learn how chess engines are structured and how UCI communication works.
- Play against a standalone engine from a compatible chess GUI.
- Experiment with move generation, search, evaluation, transposition tables, and opening books.
- Run standard perft tests and benchmark search behavior locally.

## Features

### Chess rules and position handling

- 64-bit bitboards
- Magic Bitboards for sliding-piece attacks
- Legal move generation
- Castling, en passant, promotions, and move make/unmake support
- Validated FEN parsing
- Incremental Zobrist hashing
- Repetition and 50-move draw detection

### Search

- Iterative deepening
- Fail-soft negamax with alpha-beta pruning
- Principal Variation Search
- Aspiration windows
- Quiescence search
- Transposition table
- Null-move pruning
- Late Move Reductions
- Razoring and futility pruning

### Move ordering

- Transposition-table move
- Captures ordered with MVV-LVA and SEE information
- Killer moves
- History heuristic
- Countermove heuristic

### Evaluation

- Tapered middle-game and endgame evaluation
- Material
- Piece-square tables
- Bishop pair
- Pawn structure
- Piece mobility
- Rook activity
- King safety
- Endgame terms for passed pawns and rook play

### Optional opening books

- Native loading of Polyglot `.bin` opening books
- Weighted selection from the available legal book moves

## Requirements

Before building Isolani, make sure you have:

- CMake 3.20 or newer
- A C++20 compiler, such as GCC, Clang, Apple Clang, or MSVC
- A build system supported by CMake
- A system threads library

Isolani has no external library dependencies.

## Building from source

Clone the repository first, then run the commands for your operating system.

### Linux and macOS

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The executable is created at `build/isolani`.

### Windows with PowerShell

For Visual Studio or Visual Studio Build Tools:

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

With Visual Studio generators, the executable is usually at `build\Release\isolani.exe`. With single-configuration generators such as MinGW Makefiles, it is at `build\isolani.exe`.

## Running Isolani

You can start the engine in UCI mode with no arguments:

```sh
./build/isolani
```

You can also provide `uci` explicitly:

```sh
./build/isolani uci
```

On Windows, replace `./build/isolani` with the path to `isolani.exe`.

For GUI use, add the built executable as a UCI engine. The GUI will communicate using commands such as:

- `uci` — request engine information
- `isready` — check that the engine is ready
- `position` — set a starting position or FEN
- `go` — begin a search
- `stop` — stop the current search
- `quit` — close the engine

Search runs in a separate thread, allowing stop and quit commands to be handled while a search is active.

## UCI options

| Option | Default | Description |
| --- | ---: | --- |
| `Hash` | 128 MB | Transposition-table size. Accepted values range from 1 to 2048 MB. |
| `OwnBook` | false | Enables an externally supplied opening book. |
| `BookFile` | empty | Path to a Polyglot `.bin` opening book. Setting this option loads the file and enables `OwnBook`. |

Isolani does not include an opening book. After you configure an external Polyglot book, the engine chooses a legal book move using the move weights stored in the book.

### Supported search limits

The engine supports the following `go` commands:

- Depth: `go depth <plies>`
- Node count: `go nodes <count>`
- Fixed time: `go movetime <milliseconds>`
- Chess clocks: `wtime`, `btime`, `winc`, `binc`, and `movestogo`
- Unlimited search: `go infinite`

The following UCI fields are not implemented: `ponder`, `searchmoves`, and `mate`. If these fields are present, they do not restrict the search.

The engine does not currently advertise support for MultiPV or ponder mode.

## Command-line tools

The executable also includes diagnostic commands for development and analysis. If no FEN is provided, these commands normally use the starting position.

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

- `perft` counts reachable positions at a requested depth.
- `divide` reports perft counts for each move from the root position.
- `suite` checks standard test positions against known node counts.
- `bench` runs a fixed benchmark position.
- `eval` prints the static evaluation of a position.
- `search` searches to a requested depth.
- `movetime` searches for a requested number of milliseconds.

Commands that accept a position can receive a FEN after the depth or time argument:

```sh
./build/isolani eval "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
./build/isolani search 10 "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
```

## Testing

The test suite covers board representation, move generation, perft, Zobrist hashing, search, UCI behavior, and Polyglot opening books.

Run the standard test suite with:

```sh
ctest --test-dir build --output-on-failure
```

The standard suite is designed to finish quickly. To run the deep perft test, use:

```sh
ctest --test-dir build -L full --output-on-failure
```

The deep perft test has a much longer runtime and validates approximately 40 million nodes.

## Project layout

| Path | Purpose |
| --- | --- |
| `src/` | Engine implementation and command-line entry point |
| `tests/` | Automated test programs |
| `assets/` | Windows resource and project image files |
| `docs/` | Project web page |

## Contributing

Contributions are welcome. When proposing a change, please:

1. Keep the project buildable with C++20.
2. Preserve or improve chess-rule correctness.
3. Add or update tests for meaningful behavior changes.
4. Run the standard test suite before submitting a pull request.
5. Keep changes focused and explain the motivation clearly.
