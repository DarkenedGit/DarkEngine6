# Linux unit-test harness

The engine is Windows-first and has no CMake on many Linux boxes. This script builds and runs the
unit tests that compile without d3d12, Windows APIs, or Model/glTF loading.

    scripts/linux-tests/run.sh [--no-sanitize] [gtest args...]

Needs g++ 12 or newer, gtest, and pthreads. Output goes to `$DE_LINUX_TESTS_OUT`
(default: `<repo>/linux-tests-out`, gitignored). Test files that are not in the tree are skipped,
so the source list can name files from branches that have not landed yet.

Not covered: `FoliageCollision`, `CollisionCookTests`, `PlaySession`, `TerrainGrid`, and anything
else that needs d3d12 or a loaded model. Those still need the MSVC `UnitTests` target.
