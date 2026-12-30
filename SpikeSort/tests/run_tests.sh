#!/bin/bash
# 编译并运行回归测试；加参数 address 或 thread 可开内存/线程检查器。各文件并行编译，各组并行运行。
set -e
cd "$(dirname "$0")/.."
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT  # 编译产物跑完就收走，不留在系统临时目录
export TMPDIR="$OUT"  # 几套测试同时跑时，临时文件不互相覆盖
FLAGS="-O2"; [ -n "$1" ] && FLAGS="-O1 -g -fsanitize=$1"
CXX=${CXX:-c++}
SRC="tests/core_tests.cpp tests/analysis_tests.cpp core/src/*.cpp app/state_store.cpp app/worker.cpp app/spike_log.cpp app/channel_map.cpp app/analysis.cpp"
pids=()
for f in $SRC; do
    $CXX -std=c++17 -Wall -Wextra -pthread $FLAGS -Icore/include -isystem core/third_party/eigen -Iapp -I../Engine/Processing -c "$f" -o "$OUT/$(basename "$f" .cpp).o" &
    pids+=($!)
done
for p in "${pids[@]}"; do wait "$p"; done
$CXX -pthread $FLAGS "$OUT"/*.o -o "$OUT/core_tests"
groups=$("$OUT/core_tests" --list)
pids=()
for g in $groups; do "$OUT/core_tests" "$g" > "$OUT/$g.txt" 2>&1 & pids+=($!); done
bad=0
for p in "${pids[@]}"; do wait "$p" || bad=1; done
for g in $groups; do grep -v -e '^全部通过$' -e '^$' "$OUT/$g.txt" || true; done
n=$(cat "$OUT"/*.txt | grep -c '\[通过\]' || true); m=$(cat "$OUT"/*.txt | grep -c '\[失败\]' || true)
echo; echo "通过 $n 项，失败 $m 项"
exit $bad
