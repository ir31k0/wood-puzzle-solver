# Wood Puzzle Solver

`wood-puzzle-solver` is a C++/Raylib prototype that searches solutions for a 3D 5x5x5 wooden packing puzzle and visualizes the result in real time.

The solver models the box as a 125-cell bitboard, generates all valid rotations and placements for two piece types, and runs a parallel depth-first search with pruning and dead-end caching to find the first valid arrangement. While the search runs, the app displays iteration count, elapsed solve time, and solver state (`SEARCHING`, `DONE (FOUND)`, or `DONE (NO SOLUTION)`).

When a solution is found, each placed piece is rendered as colored voxels inside the transparent box. The viewer supports orbit camera controls (right mouse drag and wheel zoom) and per-piece visibility toggles, so you can inspect the packing from any angle.

The project was developed in collaboration with OpenAI Codex gpt-5.3-codex (medium).

## Setup

### Prerequisites

- CMake `>= 3.24`
- A C++23-capable compiler
  - Windows: MSVC (Visual Studio 2022 or newer)
  - Linux: GCC 13+ or Clang 16+
  - macOS: Apple Clang with C++23 support
- Git (required because Raylib is fetched from GitHub during configuring)

### Clone

```bash
git clone https://github.com/ir31k0/wood-puzzle-solver.git
cd wood-puzzle-solver
```

## Build and Run

Raylib is downloaded automatically by CMake (`FetchContent`) on first configuring.

### Windows (PowerShell)

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
.\build\Release\wood_puzzle_solver.exe
```

### Linux / macOS

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/wood_puzzle_solver
```

## Controls

- Right mouse button and mouse move: rotate camera
- Mouse wheel: zoom
- Left-click on piece checkboxes: toggle piece visibility
