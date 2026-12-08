# arm_build.ps1 —— 交叉编译全部 .c 到 .o（thumb-freestanding-eabihf / Cortex-M33）
#
# 只到 .o 为止，不做链接：链接需要厂商 SDK 提供的 mbedtls（svc_sec.c 里的
# mbedtls_ecdsa_verify 是 extern）、EZIP 硬件 deflate、LCDC 寄存器绑定等
# 符号，本仓库不包含它们。链接脚本 src/linker/sf32lb52x_nand.ld 已经写好，
# 接上 SDK 后直接 -T 即可，不需要再改本脚本。
#
# 退出码：0 = 全部 .c 零警告通过；非 0 = 有文件编译失败或产生警告。
#
# 用法：
#   pwsh tools/arm_build.ps1
#   pwsh tools/arm_build.ps1 -Clean

[CmdletBinding()]
param(
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

function Resolve-Zig {
    if ($env:ZIG -and (Test-Path $env:ZIG)) { return $env:ZIG }
    $cmd = Get-Command zig -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $known = Join-Path $env:LOCALAPPDATA 'Temp\qwenwork\zigpy\ziglang\zig.exe'
    if (Test-Path $known) { return $known }
    throw '找不到 zig。请设置 $env:ZIG 指向 zig.exe，或把 zig 放进 PATH。'
}

$zig = Resolve-Zig
$outDir = Join-Path $root 'build\arm'
if ($Clean -and (Test-Path $outDir)) { Remove-Item -Recurse -Force $outDir }
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$files = Get-ChildItem -Recurse -File -Filter *.c (Join-Path $root 'src')
$failed = 0
$warned = 0

foreach ($f in $files) {
    # 把相对路径压成一行文件名，避免目录层级在 build/arm/ 里堆出深层树。
    $rel = $f.FullName.Substring($root.Length + 1) -replace '[\\/]', '_'
    $obj = Join-Path $outDir ($rel + '.o')

    $out = & $zig cc `
        -target thumb-freestanding-eabihf -mcpu=cortex_m33 `
        -std=c11 -Wall -Wextra `
        -DINK_TARGET_SF32 `
        -I (Join-Path $root 'include') `
        -c -o $obj $f.FullName 2>&1

    if ($LASTEXITCODE -ne 0) {
        Write-Host "FAIL $($f.Name)" -ForegroundColor Red
        Write-Host $out
        $failed++
    } elseif ($out) {
        # zig cc 把警告写到 stderr；有任何输出都视为不允许（任务要求零警告）。
        Write-Host "WARN $($f.Name)" -ForegroundColor Yellow
        Write-Host $out
        $warned++
    }
}

$objs = (Get-ChildItem -File -Filter *.o $outDir).Count
Write-Host "==> .c=$($files.Count)  .o=$objs  失败=$failed  警告=$warned"

if ($failed -gt 0 -or $warned -gt 0) {
    Write-Host '==> 交叉编译未全部通过' -ForegroundColor Red
    exit 1
}
if ($objs -ne $files.Count) {
    Write-Host '==> 目标文件数量与源文件不一致' -ForegroundColor Red
    exit 1
}
Write-Host '==> 全部 .c 交叉编译通过，零警告' -ForegroundColor Green
exit 0
