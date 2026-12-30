#!/bin/bash
# 编译并运行回归测试；加参数 address 或 thread 可开内存/线程检查器。
set -e
cd "$(dirname "$0")/.."
OUT=$(mktemp -d)
FLAGS="-O2"; [ -n "$1" ] && FLAGS="-O1 -g -fsanitize=$1"
${CXX:-c++} -std=c++17 -Wall -Wextra -pthread $FLAGS -Icore/include -isystem core/third_party/eigen -Iapp \
    tests/core_tests.cpp core/src/*.cpp app/state_store.cpp app/worker.cpp app/spike_log.cpp app/channel_map.cpp -o "$OUT/core_tests"
"$OUT/core_tests"
