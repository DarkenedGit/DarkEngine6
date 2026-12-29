#!/usr/bin/env bash
# Builds and runs the unit tests that compile on Linux: Collision, Math, Box3D, Physics, Character, Play,
# AI (Pathfinder, HSM, attack patterns), Animation player, Particle emitter caps, Terrain grass budget and
# range set, Save file names, the Inventory count, path text, scene sidecar names, skinning ring config,
# and 2D forward-scroll camera math. g++ 13 or newer (libstdc++ std::format), gtest and
# pthreads. No CMake needed.
#
#   scripts/linux-tests/run.sh [--no-sanitize] [gtest args...]
#
# Output goes to $DE_LINUX_TESTS_OUT (default: <repo>/linux-tests-out). DE_LINUX_TESTS_JOBS caps the parallel
# compiles (default: all cores). A listed source or test file that is missing from the tree fails the run, so a
# rename cannot silently drop a suite. Add a file to SRC or TESTS only once it is in the tree.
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
# DE_LINUX_TESTS_JOBS caps the parallel compiles (set it low on a shared box).
JOBS="${DE_LINUX_TESTS_JOBS:-$(nproc 2>/dev/null || echo 4)}"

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
SRC+=( AI/Pathfinder.cpp AI/PathClusters.cpp AI/Walkability.cpp AI/HsmGraph.cpp AI/HsmMachine.cpp AI/HsmState.cpp AI/AttackPattern.cpp
       AI/HsmGraphJson.cpp Animation/AnimPlayer.cpp Animation/AnimSampler.cpp Animation/AnimationSet.cpp Animation/Locomotion.cpp Character/Health.cpp
       Particles/ParticleEmitter.cpp Particles/ParticleRibbon.cpp Core/MemoryTracker.cpp Core/Json.cpp Debug/DebugProtocol.cpp Network/Packet.cpp Terrain/TerrainLodFile.cpp Save/SaveFileName.cpp Gameplay/Inventory.cpp )
SRC+=( Core/ConfinedPath.cpp Core/PathText.cpp Scene/SceneText.cpp )
SRC+=( scripts/linux-tests/LogStub.cpp scripts/linux-tests/Stubs.cpp )
SRC+=( Core/Utf16.cpp )
SRC+=( Render/SkinningRingConfig.cpp )
SRC+=( Play/AimTuningParse.cpp )
SRC+=( Sandbox2DGame/Sandbox2DCamera.cpp )

TESTS=( UnitTests/Collision/CapsuleCollisionTests.cpp UnitTests/Collision/StaticCollisionTests.cpp
        UnitTests/Collision/SweptSphereBoxTests.cpp UnitTests/Collision/SweptThinObstacleTests.cpp
        UnitTests/Collision/SweptBasicTests.cpp
        UnitTests/Physics/PhysicsWorldTests.cpp UnitTests/Physics/PhysicsSettingsTests.cpp
        UnitTests/Physics/PhysicsFiniteTests.cpp UnitTests/Physics/PhysicsRangeTests.cpp
        UnitTests/Physics/PhysicsMeshTests.cpp UnitTests/Physics/PhysicsSurfaceTests.cpp UnitTests/Physics/TerrainCollisionTests.cpp
        UnitTests/Physics/CollisionHullTests.cpp UnitTests/Terrain/HeightMapLoadTests.cpp
        UnitTests/Character/PlayerMotorTests.cpp UnitTests/Character/PlayerMotorFallTests.cpp
        UnitTests/Play/PlayBodyTests.cpp UnitTests/Play/PlayMotorSweepTests.cpp
        UnitTests/Play/ReplicatedPropsTests.cpp
        UnitTests/AI/PathfinderTests.cpp UnitTests/AI/PathClusterTests.cpp UnitTests/AI/HsmCycleTests.cpp UnitTests/AI/AiRandomTests.cpp
        UnitTests/AI/AttackPatternTests.cpp UnitTests/AI/HsmGraphJsonSaveTests.cpp
        UnitTests/Character/HealthTests.cpp UnitTests/Particles/ParticleEmitterCapsTests.cpp UnitTests/Particles/FenceSlotRetireTests.cpp
        UnitTests/Terrain/GrassBudgetTests.cpp UnitTests/Terrain/GrassRangeSetTests.cpp
        UnitTests/Animation/AnimNotifyTests.cpp UnitTests/Animation/AnimRootMotionTests.cpp
        UnitTests/Save/SaveNameOrderTests.cpp UnitTests/Gameplay/InventoryCountTests.cpp UnitTests/Core/ByteWriterTests.cpp )

TESTS+=( UnitTests/Core/Utf16Tests.cpp )
CXXFLAGS="-std=c++23 -g -O1 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-missing-field-initializers -Werror $SAN -fno-exceptions -include $ROOT/Core/JsonThrowConfig.h -I$ROOT -I$ROOT/UnitTests -I$B3/include -I$ROOT/third_party"
TESTS+=( UnitTests/Core/PathTextTests.cpp UnitTests/Scene/SceneTextTests.cpp )
TESTS+=( UnitTests/Render/SkinningRingConfigTests.cpp )
TESTS+=( UnitTests/Play/AimOffsetTests.cpp UnitTests/Play/AimSwayTests.cpp UnitTests/Play/AimPostureTests.cpp
         UnitTests/Play/AimHoldTests.cpp UnitTests/Play/AimTuningTests.cpp )
TESTS+=( UnitTests/Sandbox2D/ForwardScrollTests.cpp )
: > "$OUT/cxx.cmds"
OBJS=()
for f in "${SRC[@]}" "${TESTS[@]}"; do
    if [[ ! -f "$ROOT/$f" ]]; then
        echo "scripts/linux-tests/run.sh: listed file is missing: $f (in $ROOT)" >&2
        exit 1
    fi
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
