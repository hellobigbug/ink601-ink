#!/usr/bin/env bash
# host_build.sh —— 主机构建 + 跑全部单元测试（Linux / macOS / Git Bash）
#
# 为什么用 zig cc：目标环境没有 gcc / clang / cmake / make，而 zig cc 自带
# clang 前端与 musl 头文件，能直接吃 -std=c11 / -Wall -Wextra，
# 且同一份可执行文件还能交叉编译到 thumb-freestanding-eabihf。
#
# 退出码：0 = 编译零警告且全部用例 PASS；非 0 = 编译失败或有用例 FAIL。
#
# 用法：
#   bash tools/host_build.sh
#   bash tools/host_build.sh --no-run
#   bash tools/host_build.sh --clean

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUN=1
CLEAN=0

for a in "$@"; do
    case "$a" in
        --no-run) RUN=0 ;;
        --clean)  CLEAN=1 ;;
        *) echo "未知参数: $a" >&2; exit 64 ;;
    esac
done

if [[ -n "${ZIG:-}" && -x "${ZIG}" ]]; then
    ZIG_BIN="${ZIG}"
elif command -v zig >/dev/null 2>&1; then
    ZIG_BIN="$(command -v zig)"
else
    echo "找不到 zig。请设置 ZIG 环境变量，或把 zig 放进 PATH。" >&2
    exit 127
fi

OUT="${ROOT}/build/host"
if [[ "${CLEAN}" -eq 1 ]]; then
    rm -rf "${OUT}"
fi
mkdir -p "${OUT}"

# 显式排序：链接结果不该依赖文件系统遍历顺序。
mapfile -t SOURCES < <(
    find "${ROOT}/src" -type f -name '*.c' | LC_ALL=C sort
    find "${ROOT}/tests" -maxdepth 1 -type f -name '*.c' | LC_ALL=C sort
)

EXE="${OUT}/test.exe"
[[ "$(uname -s)" == "Linux" ]] && EXE="${OUT}/test"

# tests/ 也要进 -I：test_framework.h / test_all.h 是同目录包含。
# src/main.c 在主机分支不定义 main()（避免与 tests/test_main.c 撞符号），
# 只有 -DINK_HOST_MAIN 时才定义。
echo "==> zig cc (${#SOURCES[@]} 个 .c)"
"${ZIG_BIN}" cc -std=c11 -Wall -Wextra -O1 \
    -DINK_HOST \
    -I "${ROOT}/include" \
    -I "${ROOT}/tests" \
    -o "${EXE}" \
    "${SOURCES[@]}"

echo "==> 编译通过，零警告"

if [[ "${RUN}" -eq 0 ]]; then
    exit 0
fi

echo "==> 运行单元测试"
set +e
"${EXE}"
CODE=$?
set -e
if [[ "${CODE}" -eq 0 ]]; then
    echo "==> 全部用例 PASS"
else
    echo "==> 存在失败用例，退出码 ${CODE}" >&2
fi
exit "${CODE}"
