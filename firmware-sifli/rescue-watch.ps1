# Rescue watcher: continuously probe the chip; the moment it answers,
# restore factory firmware automatically. Run this and leave it alone.
#
# NOTE (2026-12-11): this script uses sftool's own stub and relies on the app
# being able to answer "reboot".  If the core is stuck in a fault loop, use the
# UART-DAP recovery path instead: firmware-sifli/docs/archive/救砖恢复流程_20261211.md
#
# Usage: .\rescue-watch.ps1 -Port COM8 [-Minutes 120] [-FactoryDir <dir>] [-Sftool <path>]
param(
    [string]$Port = 'COM8',
    [int]$Minutes = 120,
    [string]$FactoryDir,
    [string]$Sftool
)
if (-not $FactoryDir) {
    if ($env:BC601_FACTORY_DIR) { $FactoryDir = $env:BC601_FACTORY_DIR }
    else { $FactoryDir = Join-Path (Split-Path -Parent $PSScriptRoot) 'official-firmware\images' }
}
if (-not $Sftool) { $Sftool = $env:SIFLI_SFTOOL }
if (-not $Sftool) {
    $found = Get-Command sftool -ErrorAction SilentlyContinue
    if ($found) { $Sftool = $found.Source }
}
if (-not $Sftool) { throw "找不到 sftool：请传 -Sftool <sftool路径> 或设置环境变量 SIFLI_SFTOOL" }
$end = (Get-Date).AddMinutes($Minutes)
$probe = Join-Path $env:TEMP 'bc_rescue_probe.bin'
$n = 0
Write-Host "watching $Port for up to $Minutes min; will auto-restore on first successful read"
while ((Get-Date) -lt $end) {
    $n++
    if (Test-Path $probe) { Remove-Item $probe -Force -ErrorAction SilentlyContinue }
    & $Sftool -p $Port -c SF32LB52 -m nand --before no_reset --connect-attempts 1 `
        read_flash "$probe@0x62000000:00000040" *> $null
    if ((Test-Path $probe) -and ((Get-Item $probe).Length -ge 64)) {
        Write-Host "CHIP ANSWERED at attempt $n -- restoring factory firmware"
        & "$PSScriptRoot\restore-factory.ps1" -Port $Port -FactoryDir $FactoryDir -Sftool $Sftool
        exit $LASTEXITCODE
    }
    if ($n % 20 -eq 0) { Write-Host ("  attempt {0}, still silent" -f $n) }
    Start-Sleep -Milliseconds 400
}
Write-Host "TIMEOUT after $n attempts; chip never answered"
exit 1
