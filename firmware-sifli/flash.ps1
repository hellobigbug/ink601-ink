# 刷写 BC-601 自制固件（sftool + NAND）
#
# 用法：
#   .\flash.ps1 -Port COM9
#   .\flash.ps1 -Port COM9 -Bin release\main.bin -Ftab release\ftab.bin
#
# 设备没有磁铁时，先通过串口发 reboot 抢 bootloader 窗口。
param(
    [Parameter(Mandatory=$true)][string]$Port,
    [string]$Bin  = "$PSScriptRoot\..\release\main.bin",
    [string]$Ftab = "$PSScriptRoot\..\release\ftab.bin",
    [string]$Sftool = "D:\code\tools\sftool\sftool.exe",
    [int]$Attempts = 5
)

$ErrorActionPreference = 'Continue'
if (-not (Test-Path $Bin))  { throw "找不到 $Bin" }
if (-not (Test-Path $Ftab)) { throw "找不到 $Ftab" }

Write-Host "main.bin : $((Get-Item $Bin).Length) B"
Write-Host "ftab.bin : $((Get-Item $Ftab).Length) B"
Write-Host "port     : $Port"

for ($i = 1; $i -le $Attempts; $i++) {
    Write-Host "--- attempt $i / $Attempts : reboot 抢占下载窗口 ---"

    # 1) 串口发 reboot（设备若不在 msh 上会静默失败，不影响后面的 sftool 重试）
    try {
        $p = New-Object System.IO.Ports.SerialPort($Port, 1000000, 'None', 8, 'One')
        $p.Open(); $p.ReadExisting() | Out-Null
        $p.Write("reboot`r`n"); Start-Sleep -Milliseconds 120; $p.Close()
    } catch {
        Write-Host ("serial: " + $_.Exception.Message)
    }
    Start-Sleep -Milliseconds 250

    # 2) sftool 写 ftab(A/B) + app
    $out = & $Sftool -p $Port -c SF32LB52 -m nand --connect-attempts 12 --before no_reset `
        write_flash --no-compress --verify `
        "$Ftab@0x62000000" "$Ftab@0x62020000" "$Bin@0x620A0000" 2>&1

    if ($LASTEXITCODE -eq 0) {
        Write-Host "FLASH OK on attempt $i" -ForegroundColor Green
        exit 0
    }
    $out | Select-Object -Last 2 | Write-Host
}

Write-Host "FLASH FAILED —— 检查 USB 线 / 端口号 / 是否进了下载模式" -ForegroundColor Red
exit 1
