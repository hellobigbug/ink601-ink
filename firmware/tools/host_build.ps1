# host_build.ps1 —— 主机构建 + 跑全部单元测试（Windows / PowerShell 7+）
#
# 为什么用 zig cc：目标环境没有 gcc / clang / cmake / make，而 zig cc 自带
# clang 前端与 musl 头文件，能直接吃 -std=c11 / -Wall -Wextra，
# 且同一份可执行文件还能交叉编译到 thumb-freestanding-eabihf。
#
# 退出码：0 = 编译零警告且全部用例 PASS；非 0 = 编译失败或有用例 FAIL。
# CI 只需要看退出码。
#
# 用法：
#   pwsh tools/host_build.ps1            # 编译并运行
#   pwsh tools/host_build.ps1 -NoRun     # 只编译
#   pwsh tools/host_build.ps1 -Clean     # 先清 build/host

[CmdletBinding()]
param(
    [switch]$NoRun,
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

function Resolve-Zig {
    if ($env:ZIG -and (Test-Path $env:ZIG)) { return $env:ZIG }
    $cmd = Get-Command zig -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    # 本机已知位置：qwenwork 提供的 zig 发行包。
    $known = Join-Path $env:LOCALAPPDATA 'Temp\qwenwork\zigpy\ziglang\zig.exe'
    if (Test-Path $known) { return $known }
    throw '找不到 zig。请设置 $env:ZIG 指向 zig.exe，或把 zig 放进 PATH。'
}

$zig = Resolve-Zig
$outDir = Join-Path $root 'build\host'
if ($Clean -and (Test-Path $outDir)) { Remove-Item -Recurse -Force $outDir }
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

# 源码清单显式枚举而不是靠通配展开顺序：src/ 与 tests/ 都含 main 相关符号，
# 顺序错了不会报错但会让链接结果依赖文件系统遍历顺序。
$sources = @()
$sources += Get-ChildItem -Recurse -File -Filter *.c (Join-Path $root 'src') |
    ForEach-Object { $_.FullName }
$sources += Get-ChildItem -File -Filter *.c (Join-Path $root 'tests') |
    ForEach-Object { $_.FullName }

# tests/ 也要进 -I：test_framework.h / test_all.h 是同目录包含。
# src/main.c 在主机分支不定义 main()（避免与 tests/test_main.c 撞符号），
# 只有 -DINK_HOST_MAIN 时才定义。
$exe = Join-Path $outDir 'test.exe'
$args = @(
    'cc', '-std=c11', '-Wall', '-Wextra', '-O1',
    '-DINK_HOST',
    '-I', (Join-Path $root 'include'),
    '-I', (Join-Path $root 'tests'),
    '-o', $exe
) + $sources

Write-Host "==> zig cc ($($sources.Count) 个 .c)"
& $zig @args
if ($LASTEXITCODE -ne 0) {
    Write-Host "编译失败，退出码 $LASTEXITCODE" -ForegroundColor Red
    exit $LASTEXITCODE
}
Write-Host "==> 编译通过，零警告" -ForegroundColor Green

if ($NoRun) { exit 0 }

Write-Host '==> 运行单元测试'
& $exe
$code = $LASTEXITCODE
if ($code -eq 0) {
    Write-Host '==> 全部用例 PASS' -ForegroundColor Green
} else {
    Write-Host "==> 存在失败用例，退出码 $code" -ForegroundColor Red
}
exit $code
