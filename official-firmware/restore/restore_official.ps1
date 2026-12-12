# Restore OBOOK bc_601 to official firmware (NAND full image).
# Usage:
#   powershell -ExecutionPolicy Bypass -File .\restore_official.ps1 [-Port COM9]
# The tool returns 0 even on failure; this script checks FINAL_PASS in the log.

param(
    [string]$Port = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$images = Join-Path (Split-Path -Parent $root) "images"
$tool = Join-Path $root "ImgDownUart.exe"
$ram = Join-Path $root "ram_patch_52X_NAND.bin"
$sig = Join-Path $root "sig_pub.der"

if (-not (Test-Path $tool)) { throw "ImgDownUart.exe not found: $tool" }
if (-not (Test-Path $images)) { throw "images folder not found: $images" }

if (-not $Port) {
    $dev = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
           Where-Object { $_.InstanceId -like "*VID_1A86*" } |
           Select-Object -First 1
    if ($dev -and ($dev.FriendlyName -match "(COM\d+)")) { $Port = $matches[1] }
}
if (-not $Port) {
    throw "CH340 serial port not found. Connect the magnet adapter, or pass -Port COMx."
}
Write-Host "Using port $Port"

# name, load address (official packaging order)
$map = @(
    @("ftab.bin",       0x62000000),
    @("ftab_b.bin",     0x62020000),
    @("bootloader.bin", 0x62060000),
    @("ER_IROM1.bin",   0x62100000),
    @("sys.bin",        0x62080000),
    @("root.bin",       0x62940000),
    @("dyn.bin",        0x64E60000),
    @("epdui.bin",      0x69000000),
    @("nvm.bin",        0x69A00000)
)

$listLines = New-Object System.Collections.Generic.List[string]
$listLines.Add("[FILEINFO]")
$i = 0
foreach ($m in $map) {
    $path = Join-Path $images $m[0]
    if (-not (Test-Path $path)) { throw "missing image: $path" }
    $listLines.Add("FILE$i=$path")
    $listLines.Add(("ADDR{0}=0x{1:X8}" -f $i, [int64]$m[1]))
    $i++
}
$listLines.Add("NUM=$($map.Count)")
$listLines.Add("")
$listLines.Add("[UART_PRESET]")
$listLines.Add("RAM_PATCH=$ram")
$listLines.Add("SIG_PUB=$sig")

$list = Join-Path $env:TEMP "bc601_official_list.txt"
$log = Join-Path $env:TEMP "bc601_official_flash.log"
[System.IO.File]::WriteAllLines($list, $listLines, [System.Text.Encoding]::GetEncoding(936))
if (Test-Path $log) { Remove-Item $log -Force }

Write-Host "Flashing official firmware (this takes several minutes)..."
Write-Host "WARNING: all user data on NAND will be erased."
& $tool --func 0 --port $Port --baund 1000000 --loadram 1 --postact 1 `
        --device SF32LB52X_NAND --file $list --verify --log $log

$text = ""
if (Test-Path $log) { $text = Get-Content $log -Raw -Encoding Default }
if ($text -match "FINAL_PASS") {
    Write-Host ""
    Write-Host "RESTORE PASS" -ForegroundColor Green
    Write-Host "Unplug the magnet adapter. The device will boot the official firmware."
    exit 0
}

Write-Host ""
Write-Host "RESTORE FAIL" -ForegroundColor Red
Write-Host "Check the log: $log"
Write-Host "If the port wedged, replug the CH340 adapter or restart it in Device Manager, then retry."
exit 1
