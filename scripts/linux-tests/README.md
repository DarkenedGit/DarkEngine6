# Linux unit-test harness

The engine is Windows-first and has no CMake on many Linux boxes. This script builds and runs the
unit tests that compile without d3d12, Windows APIs, or Model/glTF loading.

    scripts/linux-tests/run.sh [--no-sanitize] [gtest args...]

Needs g++ 13 or newer (libstdc++ `std::format`), gtest, and pthreads. The script `cd`s to the repo root, so it can be started from any working directory. Output goes to `$DE_LINUX_TESTS_OUT`
(default: `<repo>/linux-tests-out`, gitignored). `DE_LINUX_TESTS_JOBS=3` caps the parallel compiles
(default: all cores). A source or test file named in `run.sh` that is not in the tree fails the run, so a
rename cannot silently drop a suite; add a file only once it has landed.

Not covered: `FoliageCollision`, `CollisionCookTests`, `PlaySession`, `TerrainGrid`, and anything
else that needs d3d12 or a loaded model. Those still need the MSVC `UnitTests` target.
