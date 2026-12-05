#!/usr/bin/env bash
# Builds and runs the unit tests that compile on Linux: Collision, Math, Box3D, Physics, and the
# Play/Character code that only needs those. g++ 13 or newer (libstdc++ std::format), gtest and pthreads. No CMake needed.
#
#   scripts/linux-tests/run.sh [--no-sanitize] [gtest args...]
#
# Output goes to $DE_LINUX_TESTS_OUT (default: <repo>/linux-tests-out). Test files that don't
# exist in the tree are skipped, so the list can name files from branches that haven't landed.
# Not covered: anything that needs d3d12, Windows APIs or Model/glTF loading (FoliageCollision,
# CollisionCookTests, PlaySession, TerrainGrid). Those still need the MSVC build.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"
OUT="${DE_LINUX_TESTS_OUT:-$ROOT/linux-tests-out}"
SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
if [[ "${1:-}" == "--no-sanitize" ]]; then SAN=""; shift; fi

cxx_major="$(g++ -dumpfullversion -dumpversion 2>/dev/null | cut -d. -f1)"
if [[ -z "$cxx_major" || "$cxx_major" -lt 13 ]]; then
    echo "scripts/linux-tests/run.sh needs g++ 13 or newer (libstdc++ std::format). Found: $(g++ --version 2>/dev/null | head -1 || echo none)" >&2
    exit 1
fi

mkdir -p "$OUT/box3d"
B3="$ROOT/third_party/box3d"
JOBS="$(nproc 2>/dev/null || echo 4)"

require_glob()
{
    # usage: require_glob destvar pattern ; expands pattern under ROOT, fails if it matches nothing
    local -n _out="$1"
    local pattern="$2"
    shopt -s nullglob
    local matches=($pattern)
    shopt -u nullglob
    if [[ ${#matches[@]} -eq 0 ]]; then
        echo "scripts/linux-tests/run.sh: no files matched $pattern (in $ROOT)" >&2
        exit 1
    fi
    _out=("${matches[@]}")
}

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
require_glob B3_SRC "$B3/src/*.c"
: > "$OUT/b3.cmds"
for src in "${B3_SRC[@]}"; do
    obj="$OUT/box3d/$(basename "$src" .c).o"
    if [[ ! -f "$obj" || "$src" -nt "$obj" ]]; then
        printf "gcc -std=c17 -O1 -g -msse2 -I%s/include -I%s/src -c %s -o %s\n" "$B3" "$B3" "$src" "$obj" >> "$OUT/b3.cmds"
    fi
done
compile_list "$OUT/b3.cmds"
rm -f "$OUT/libbox3d.a"
ar rcs "$OUT/libbox3d.a" "$OUT"/box3d/*.o

require_glob MATH_SRC "Math/*.cpp"
require_glob PHYS_SRC "Physics/*.cpp"
SRC=( "${MATH_SRC[@]}" Collision/StaticCollision.cpp Collision/SweptCollision.cpp Collision/CapsuleCollision.cpp
      Render/Frustum3f.cpp ECS/World.cpp Core/ContentRoots.cpp Terrain/HeightMap.cpp
      Character/PlayerMotor.cpp Play/PlayBody.cpp Play/ReplicatedProps.cpp )
for f in "${PHYS_SRC[@]}"; do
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
