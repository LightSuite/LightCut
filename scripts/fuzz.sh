#!/usr/bin/env bash
# Fuzzing con ASan y UBSan en Linux o WSL. Uso: scripts/fuzz.sh casos semilla...
set -eu
N="$1"; shift
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${FUZZ_DIR:-/tmp/lightcut-fuzz}"; mkdir -p "$OUT"
JOBS="${FUZZ_JOBS:-$(( $(nproc) > 2 ? $(nproc) - 2 : 1 ))}"
SEEDS=(); for s in "$@"; do SEEDS+=("$(realpath "$s")"); done
cp -r "$ROOT/src/core" "$ROOT/src/tests/fuzz.cpp" "$OUT/"; sed -i 's|\.\./core/|core/|' "$OUT/fuzz.cpp"
cd "$OUT"
for f in fuzz.cpp core/mp4_reader.cpp core/mp4_plan.cpp core/mp4_writer.cpp core/sound.cpp core/new_sound.cpp; do
  g++ -std=c++17 -O1 -g -D_GLIBCXX_ASSERTIONS -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all -c "$f" -o "$(basename "$f" .cpp).o" &
done
wait
g++ -fsanitize=address,undefined fuzz.o mp4_reader.o mp4_plan.o mp4_writer.o sound.o new_sound.o -o fuzz
export ASAN_OPTIONS=detect_leaks=0:allocator_may_return_null=0:max_allocation_size_mb=1024
if [ "$N" = "--file" ]; then exec ./fuzz --file "${SEEDS[@]}"; fi
pids=()
for ((i = 0; i < JOBS; i++)); do
  ./fuzz $((N * i / JOBS)) $((N * (i + 1) / JOBS)) "${SEEDS[@]}" > "log_$i" 2>&1 & pids+=($!)
done
bad=0; for p in "${pids[@]}"; do wait "$p" || bad=1; done
if [ $bad = 1 ]; then grep -hE "FALLA|ERROR|runtime error|#[0-6] " log_* | head -40; echo FUZZ_FAIL; exit 1; fi
cat log_*; echo "FUZZ_OK $N casos en $JOBS procesos"
