# Restore the factory BC-601 firmware from the original package.
#
# Why a dedicated script: our firmware is 5.3 MB at 0x620A0000, which covers
# the factory sys partition tail (0x62080000 + 0x60000) and BOTH factory app
# slots (0x62100000 and 0x62460000). A restore that only writes ftab + app A
# leaves slot B holding our data, and the SBL switches to slot B whenever the
# RTC OTA state says so. So both slots must be written back.
#
# Usage: .\restore-factory.ps1 -Port COM8 [-FactoryDir <dir>] [-WithResources]
#
# -WithResources additionally rewrites root (0x62940000, /fonts etc.) and epdui
# (0x69000000, /epdui/epdui_config). Needed when the system UI shows tofu
# (Chinese -> boxes): the custom-era firmware/font experiments can corrupt the
# font files in root. Off by default to preserve user data.
param(
    [Parameter(Mandatory=$true)][string]$Port,
    [string]$FactoryDir,
    [string]$Sftool,
    [int]$Attempts = 6,
    [switch]$WithResources
)

$ErrorActionPreference = 'Continue'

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
if (-not (Test-Path $FactoryDir)) {
    throw "找不到官方固件包目录：$FactoryDir。请把你的官方固件包放到该目录，或用 -FactoryDir / 环境变量 BC601_FACTORY_DIR 指定（官方镜像不随本仓库分发）。"
}

$files = @{
    Ftab = Join-Path $FactoryDir 'ftab.bin'
    FtabB = Join-Path $FactoryDir 'ftab_b.bin'
    Sbl = Join-Path $FactoryDir 'bootloader.bin'
    App = Join-Path $FactoryDir 'ER_IROM1.bin'
    Sys = Join-Path $FactoryDir 'sys.bin'
    Root = Join-Path $FactoryDir 'root.bin'
    Epdui = Join-Path $FactoryDir 'epdui.bin'
}
$required = @('Ftab','FtabB','Sbl','App','Sys')
if ($WithResources) { $required += @('Root','Epdui') }
foreach ($k in $required) {
    if (-not (Test-Path $files[$k])) { throw "file not found: $($files[$k])" }
}

function Invoke-Sftool([string[]]$CmdArgs) {
    $ok = $false
    for ($i = 1; $i -le $Attempts -and -not $ok; $i++) {
        try {
            $p = New-Object System.IO.Ports.SerialPort($Port, 1000000, 'None', 8, 'One')
            $p.Open(); $p.ReadExisting() | Out-Null
            $p.Write('reboot'); $p.Write([char]13)
            Start-Sleep -Milliseconds 120; $p.Close()
        } catch {}
        Start-Sleep -Milliseconds 300
        & $Sftool @CmdArgs *> $null
        if ($LASTEXITCODE -eq 0) { $ok = $true }
        else { Write-Host ("  connect attempt {0} failed" -f $i) }
    }
    return $ok
}

$common = @('-p', $Port, '-c', 'SF32LB52', '-m', 'nand', '--before', 'no_reset')

foreach ($k in @('Ftab','FtabB','Sbl','App','Sys')) {
    Write-Host ("{0,-6}: {1}" -f $k, (Get-Item $files[$k]).Length)
}

# Addresses follow downfile.ini. App A and app B are separate slots.
$targets = @(
    "$($files.Ftab)@0x62000000",
    "$($files.FtabB)@0x62020000",
    "$($files.Sbl)@0x62060000",
    "$($files.Sys)@0x62080000",
    "$($files.App)@0x62100000",
    "$($files.App)@0x62460000")
if ($WithResources) {
    $targets += @("$($files.Root)@0x62940000", "$($files.Epdui)@0x69000000")
    Write-Host "including root + epdui (fonts / epdui_config)" -ForegroundColor Yellow
}
$write = $common + @('--connect-attempts', '8', 'write_flash', '--no-compress', '--verify') + $targets
if (-not (Invoke-Sftool $write)) { Write-Host "RESTORE FAILED (write)" -ForegroundColor Red; exit 1 }
Write-Host "write OK" -ForegroundColor Green

# Read back the headers of every region and compare byte by byte.
$tmp = Join-Path $env:TEMP ("bc601_restore_" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tmp | Out-Null
$vf = Join-Path $tmp 'ftab.bin'
$vfb = Join-Path $tmp 'ftab_b.bin'
$vs = Join-Path $tmp 'sbl.bin'
$vsys = Join-Path $tmp 'sys.bin'
$va = Join-Path $tmp 'app_a.bin'
$vb = Join-Path $tmp 'app_b.bin'
$readTargets = @(
    "$vf@0x62000000:00000400",
    "$vfb@0x62020000:00000400",
    "$vs@0x62060000:00000010",
    "$vsys@0x62080000:00000010",
    "$va@0x62100000:00000010",
    "$vb@0x62460000:00000010")
if ($WithResources) {
    $vroot = Join-Path $tmp 'root.bin'
    $vepdui = Join-Path $tmp 'epdui.bin'
    $readTargets += @("$vroot@0x62940000:00000400", "$vepdui@0x69000000:00000400")
}
$read = $common + @('--connect-attempts', '8', 'read_flash') + $readTargets
if (-not (Invoke-Sftool $read)) { Write-Host "RESTORE OK, but read-back verify failed to connect" -ForegroundColor Yellow; exit 0 }

$bad = 0
$pairs = @(
    @($files.Ftab, $vf), @($files.FtabB, $vfb), @($files.Sbl, $vs),
    @($files.Sys, $vsys), @($files.App, $va), @($files.App, $vb)
)
if ($WithResources) { $pairs += @(@($files.Root, $vroot), @($files.Epdui, $vepdui)) }
foreach ($pair in $pairs) {
    $a = [IO.File]::ReadAllBytes($pair[0]); $b = [IO.File]::ReadAllBytes($pair[1])
    $diff = 0
    for ($i = 0; $i -lt $b.Length; $i++) { if ($a[$i] -ne $b[$i]) { $diff++ } }
    if ($diff -ne 0) { $bad++; Write-Host ("MISMATCH in {0} -> {1}" -f (Split-Path -Leaf $pair[0]), (Split-Path -Leaf $pair[1])) -ForegroundColor Red }
}
Remove-Item -Recurse -Force $tmp
if ($bad -eq 0) { Write-Host "RESTORE OK (verified by read-back)" -ForegroundColor Green; exit 0 }
Write-Host "RESTORE FAILED (read-back mismatch)" -ForegroundColor Red; exit 1
