# Flash BC-601 custom firmware (sftool over NAND).
# Usage: .\flash.ps1 -Port COM8
# Without a magnet, send "reboot" over serial first to catch the bootloader window.
param(
    [Parameter(Mandatory=$true)][string]$Port,
    [string]$Bin,
    [string]$Ftab,
    [string]$Sftool,
    [int]$Attempts = 5
)

$RepoRoot = Split-Path -Parent $PSScriptRoot
if (-not $Bin)    { $Bin    = Join-Path $RepoRoot (Join-Path 'release' 'main.bin') }
if (-not $Ftab)   { $Ftab   = Join-Path $RepoRoot (Join-Path 'release' 'ftab.bin') }
if (-not $Sftool) { $Sftool = 'D:\code\tools\sftool\sftool.exe' }

$ErrorActionPreference = 'Continue'
if (-not (Test-Path $Bin))  { throw "main.bin not found: $Bin" }
if (-not (Test-Path $Ftab)) { throw "ftab.bin not found: $Ftab" }

Write-Host ("main.bin : {0} B" -f (Get-Item $Bin).Length)
Write-Host ("ftab.bin : {0} B" -f (Get-Item $Ftab).Length)
Write-Host ("port     : {0}" -f $Port)

for ($i = 1; $i -le $Attempts; $i++) {
    Write-Host ("--- attempt {0}/{1} : reboot to catch bootloader ---" -f $i, $Attempts)

    try {
        $p = New-Object System.IO.Ports.SerialPort($Port, 1000000, 'None', 8, 'One')
        $p.Open(); $p.ReadExisting() | Out-Null
        $p.Write("reboot`r`n"); Start-Sleep -Milliseconds 120; $p.Close()
    } catch {
        Write-Host ("serial: " + $_.Exception.Message)
    }
    Start-Sleep -Milliseconds 250

    $out = & $Sftool -p $Port -c SF32LB52 -m nand --connect-attempts 12 --before no_reset `
        write_flash --no-compress --verify `
        "$Ftab@0x62000000" "$Ftab@0x62020000" "$Bin@0x620A0000" 2>&1

    if ($LASTEXITCODE -eq 0) {
        Write-Host ("FLASH OK on attempt {0}" -f $i) -ForegroundColor Green
        exit 0
    }
    $out | Select-Object -Last 2 | Write-Host
}

Write-Host "FLASH FAILED - check USB cable / port / download mode" -ForegroundColor Red
exit 1