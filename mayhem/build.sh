#!/usr/bin/env bash
#
# mayhem/build.sh — builds the Radient fuzz harnesses (sanitized, with DiligentCore/DiligentTools/DiligentFX
# compiled in the same instrumented build) plus the known-answer oracle binary. Runs in the commit image as
# `mayhem` in /mayhem; offline: every dependency comes from /opt/toolchains/deps (see mayhem/Dockerfile).
set -euo pipefail

[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
: "${STANDALONE_FUZZ_MAIN:=/opt/mayhem/StandaloneFuzzTargetMain.c}"
export SANITIZER_FLAGS DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS STANDALONE_FUZZ_MAIN

cd "$SRC"
B="$SRC/mayhem/build"
# SanCov on the libraries too (not only the harness), so libFuzzer sees coverage inside Radient/DiligentTools.
COV_FLAGS="-fsanitize=fuzzer-no-link"

# 1) Sanitized build: libraries + harnesses (ASan+UBSan halting, DWARF 3). The compiler is reached by name.
cmake -S mayhem/superbuild -B "$B/fuzz" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DLSAN_OFF_SRC="$SRC/mayhem/lsan_off.cc" \
  -DCMAKE_C_FLAGS="$SANITIZER_FLAGS $COV_FLAGS $DEBUG_FLAGS" \
  -DCMAKE_CXX_FLAGS="$SANITIZER_FLAGS $COV_FLAGS $DEBUG_FLAGS" \
  -DCMAKE_C_FLAGS_RELWITHDEBINFO="-O1" -DCMAKE_CXX_FLAGS_RELWITHDEBINFO="-O1" \
  -DCMAKE_EXE_LINKER_FLAGS="$SANITIZER_FLAGS $COV_FLAGS" >/dev/null
cmake --build "$B/fuzz" -j"$MAYHEM_JOBS" --target \
  fuzz_radient_obj fuzz_radient_gltf fuzz_radient_glb fuzz_radient_texture fuzz_radient_uri fuzz_radient_uri-standalone \
  radient_oracle fuzz_radient_obj-standalone fuzz_radient_gltf-standalone fuzz_radient_glb-standalone fuzz_radient_texture-standalone \
  fuzz_radient_mesh fuzz_radient_sceneops fuzz_radient_mesh-standalone fuzz_radient_sceneops-standalone
for t in obj gltf glb texture uri mesh sceneops; do
  cp -f "$B/fuzz/bin/fuzz_radient_$t" "$B/fuzz/bin/fuzz_radient_$t-standalone" "$SRC/"
done
cp -f "$B/fuzz/bin/radient_oracle" "$SRC/radient_oracle"

# 2) Upstream's own gtest suite (Tests/RadientTest), a separate clean build with the project's NORMAL flags (no
# sanitizers, no SanCov) so mayhem/test.sh only runs it. googletest comes from Core's ThirdParty submodule and
# cpp-httplib (the suite's loopback HTTP server) from /opt/toolchains/deps; nothing is fetched.
cmake -S mayhem/superbuild -B "$B/test" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DUPSTREAM_TESTS=ON \
  -DLSAN_OFF_SRC="$SRC/mayhem/lsan_off.cc" \
  -DCMAKE_C_FLAGS="-g -gdwarf-3" -DCMAKE_CXX_FLAGS="-g -gdwarf-3" >/dev/null
cmake --build "$B/test" -j"$MAYHEM_JOBS" --target RadientTest
cp -f "$B/test/DiligentFX/Tests/RadientTest/RadientTest" "$SRC/RadientTest"
