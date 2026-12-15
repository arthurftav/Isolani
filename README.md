# Isolani 2.0

Isolani is a C++20 UCI chess engine, named after the isolated queen pawn.

Repository: https://github.com/arthurftav/Isolani

## Build

```powershell
set PATH=C:\mingw64\bin;%PATH%
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXE_LINKER_FLAGS="-static"
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

The primary executable is `isolani.exe` on Windows.
