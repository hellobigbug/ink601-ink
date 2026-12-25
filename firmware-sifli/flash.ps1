# Flash BC-601 custom firmware (sftool over SPI NAND).
#
# Usage: .\flash.ps1 -Port COM8
# Without a magnet, send "reboot" over serial first to catch the bootloader window.
# After writing, the first 64 bytes of ftab / SBL / app are read back and compared.
param(
    [Parameter(Mandatory=$true)][string]$Port,
    [string]$Bin,
    [string]$Ftab,
    [string]$Sbl,
    [string]$FontStage,
    [string]$Sftool,
    [int]$Attempts = 6
)

$RepoRoot = Split-Path -Parent $PSScriptRoot
$rel = Join-Path $RepoRoot 'release'
if (-not $Bin)    { $Bin    = Join-Path $rel 'main.bin' }
if (-not $Ftab)   { $Ftab   = Join-Path $rel 'ftab.bin' }
if (-not $Sbl)    { $Sbl    = Join-Path $rel 'bootloader.bin' }
if (-not $FontStage) { $FontStage = Join-Path $rel 'fontstage.bin' }
if (-not $Sftool) { $Sftool = $env:SIFLI_SFTOOL }
if (-not $Sftool) {
    $found = Get-Command sftool -ErrorAction SilentlyContinue
    if ($found) { $Sftool = $found.Source }
}
if (-not $Sftool) { throw "找不到 sftool：请传 -Sftool <sftool路径> 或设置环境变量 SIFLI_SFTOOL" }

$ErrorActionPreference = 'Continue'
foreach ($f in @($Bin, $Ftab, $Sbl)) {
    if (-not (Test-Path $f)) { throw "file not found: $f" }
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

# Addresses must match release/ftab.bin (factory-compatible layout):
#   ftab 0x62000000 (+ backup 0x62020000), SBL 0x62060000, app 0x620A0000
$common = @('-p', $Port, '-c', 'SF32LB52', '-m', 'nand', '--before', 'no_reset')
Write-Host ("ftab.bin       : {0} B" -f (Get-Item $Ftab).Length)
Write-Host ("bootloader.bin : {0} B" -f (Get-Item $Sbl).Length)
Write-Host ("main.bin       : {0} B" -f (Get-Item $Bin).Length)

# The app region declared in ptab.yaml is 0x600000 (6 MB) at 0x620A0000.
# Beyond that it would run into dfu_flash_code at 0x626A0000.
$appSize = (Get-Item $Bin).Length
$appMax = 0x600000
if ($appSize -gt $appMax) {
    Write-Host ("main.bin exceeds the 6 MB app region (0x{0:X} > 0x{1:X})" -f $appSize, $appMax) -ForegroundColor Red
    exit 1
}
Write-Host ("app region     : 0x620A0000 + 0x600000, used {0:P0}, free {1} B" -f ($appSize / $appMax), ($appMax - $appSize))
Write-Host "note: this overwrites the factory sys tail and BOTH factory app slots; use restore-factory.ps1 to go back." -ForegroundColor DarkGray

$write = $common + @('--connect-attempts', '8', 'write_flash', '--no-compress', '--verify',
    "$Ftab@0x62000000", "$Ftab@0x62020000", "$Sbl@0x62060000", "$Bin@0x620A0000")
# Font staging image (raw NAND 0x66000000). Written only if present; firmware copies it to /assets on first boot.
if (Test-Path $FontStage) {
    $write += "$FontStage@0x66000000"
    Write-Host ("fontstage.bin  : {0} B at 0x66000000" -f (Get-Item $FontStage).Length)
}
if (-not (Invoke-Sftool $write)) { Write-Host "FLASH FAILED (write)" -ForegroundColor Red; exit 1 }
Write-Host "write OK" -ForegroundColor Green

# Verify: read back the headers of all three regions.
$tmp = Join-Path $env:TEMP ("bc601_verify_" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tmp | Out-Null
$vf = Join-Path $tmp 'ftab.bin'; $vs = Join-Path $tmp 'sbl.bin'; $va = Join-Path $tmp 'app.bin'
$read = $common + @('--connect-attempts', '8', 'read_flash',
    "$vf@0x62000000:00000400", "$vs@0x62060000:00000010", "$va@0x620A0000:00000010")
if (-not (Invoke-Sftool $read)) { Write-Host "FLASH OK, but read-back verify failed to connect" -ForegroundColor Yellow; exit 0 }

$bad = 0
foreach ($pair in @(@($Ftab, $vf), @($Sbl, $vs), @($Bin, $va))) {
    $a = [IO.File]::ReadAllBytes($pair[0]); $b = [IO.File]::ReadAllBytes($pair[1])
    $diff = 0
    for ($i = 0; $i -lt $b.Length; $i++) { if ($a[$i] -ne $b[$i]) { $diff++ } }
    if ($diff -ne 0) { $bad++; Write-Host ("MISMATCH in {0}" -f (Split-Path -Leaf $pair[0])) -ForegroundColor Red }
}
Remove-Item -Recurse -Force $tmp
if ($bad -eq 0) { Write-Host "FLASH OK (verified by read-back)" -ForegroundColor Green; exit 0 }
Write-Host "FLASH FAILED (read-back mismatch)" -ForegroundColor Red; exit 1
