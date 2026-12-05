#!/usr/bin/env bash
# Builds and runs the unit tests that compile on Linux: Collision, Math, Box3D, Physics, and the
# Play/Character code that only needs those. g++ 12 or newer, gtest and pthreads. No CMake needed.
#
#   scripts/linux-tests/run.sh [--no-sanitize] [gtest args...]
#
# Output goes to $DE_LINUX_TESTS_OUT (default: <repo>/linux-tests-out). Test files that don't
# exist in the tree are skipped, so the list can name files from branches that haven't landed.
# Not covered: anything that needs d3d12, Windows APIs or Model/glTF loading (FoliageCollision,
# CollisionCookTests, PlaySession, TerrainGrid). Those still need the MSVC build.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="${DE_LINUX_TESTS_OUT:-$ROOT/linux-tests-out}"
SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
if [[ "${1:-}" == "--no-sanitize" ]]; then SAN=""; shift; fi
mkdir -p "$OUT/box3d"
B3="$ROOT/third_party/box3d"
JOBS="$(nproc 2>/dev/null || echo 4)"

compile_list()
{
    # One shell command per line. Runs up to $JOBS at a time and fails if any command does.
    local file="$1"
    if [[ ! -s "$file" ]]; then
        return 0
    fi
    xargs -P "$JOBS" -I{} bash -c '{}' < "$file"
}

# --- Box3D (C17, no sanitizers: its SSE loads trip UBSan alignment checks), rebuilt only when a
# source is newer than its object.
: > "$OUT/b3.cmds"
for src in "$B3"/src/*.c; do
    obj="$OUT/box3d/$(basename "$src" .c).o"
    if [[ ! -f "$obj" || "$src" -nt "$obj" ]]; then
        printf "gcc -std=c17 -O1 -g -msse2 -I%s/include -I%s/src -c %s -o %s\n" "$B3" "$B3" "$src" "$obj" >> "$OUT/b3.cmds"
    fi
done
compile_list "$OUT/b3.cmds"
rm -f "$OUT/libbox3d.a"
ar rcs "$OUT/libbox3d.a" "$OUT"/box3d/*.o

SRC=( Math/*.cpp Collision/StaticCollision.cpp Collision/SweptCollision.cpp Collision/CapsuleCollision.cpp
      Render/Frustum3f.cpp ECS/World.cpp Core/ContentRoots.cpp Terrain/HeightMap.cpp
      Character/PlayerMotor.cpp Play/PlayBody.cpp Play/ReplicatedProps.cpp )
for f in Physics/*.cpp; do
    [[ "$f" == *Foliage* ]] || SRC+=("$f")
done
SRC+=( scripts/linux-tests/LogStub.cpp scripts/linux-tests/Stubs.cpp )

TESTS=( UnitTests/Collision/CapsuleCollisionTests.cpp UnitTests/Collision/StaticCollisionTests.cpp
        UnitTests/Collision/SweptSphereBoxTests.cpp UnitTests/Collision/SweptThinObstacleTests.cpp
        UnitTests/Collision/SweptBasicTests.cpp
        UnitTests/Physics/PhysicsWorldTests.cpp UnitTests/Physics/PhysicsSettingsTests.cpp
        UnitTests/Physics/PhysicsFiniteTests.cpp UnitTests/Physics/PhysicsRangeTests.cpp
        UnitTests/Physics/PhysicsMeshTests.cpp UnitTests/Physics/TerrainCollisionTests.cpp
        UnitTests/Physics/CollisionHullTests.cpp UnitTests/Terrain/HeightMapLoadTests.cpp
        UnitTests/Character/PlayerMotorTests.cpp UnitTests/Character/PlayerMotorFallTests.cpp
        UnitTests/Play/PlayBodyTests.cpp UnitTests/Play/PlayMotorSweepTests.cpp
        UnitTests/Play/ReplicatedPropsTests.cpp )

CXXFLAGS="-std=c++20 -g -O1 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Werror $SAN -fno-exceptions -I$ROOT -I$ROOT/UnitTests -I$B3/include -I$ROOT/third_party"
: > "$OUT/cxx.cmds"
OBJS=()
for f in "${SRC[@]}" "${TESTS[@]}"; do
    [[ -f "$ROOT/$f" ]] || continue
    obj="$OUT/$(echo "$f" | tr '/' '_').o"
    OBJS+=("$obj")
    if [[ ! -f "$obj" || "$ROOT/$f" -nt "$obj" ]]; then
        printf "g++ %s -c %s -o %s\n" "$CXXFLAGS" "$ROOT/$f" "$obj" >> "$OUT/cxx.cmds"
    fi
done
compile_list "$OUT/cxx.cmds"

# shellcheck disable=SC2086
g++ $SAN "${OBJS[@]}" "$OUT/libbox3d.a" -lgtest -lgtest_main -lpthread -o "$OUT/linux-tests"
exec "$OUT/linux-tests" "$@"
