# 一键编译 BC-601 固件
param(
    [string]$Sdk      = "D:\code\sifli-sdk",
    [string]$Toolchain = "D:\code\toolchain\gnu_gcc\arm_gcc_14.2.1\bin",
    [int]$Jobs = 8
)

$ErrorActionPreference = 'Stop'
$root = Join-Path $PSScriptRoot "firmware-sifli"

$env:SIFLI_SDK     = "$Sdk/"
$env:RTT_CC        = "gcc"
$env:RTT_EXEC_PATH = $Toolchain
$env:PYTHONPATH    = "$Sdk\tools\build;$Sdk\tools"
$env:PATH          = "$Toolchain;$env:PATH"
# 本板用 sftool 刷机；SDK 的 JLink 脚本生成在 PTAB v3 下会报错，直接跳过
$env:BC601_SKIP_JLINK_SCRIPT = "1"
# 与原厂一致：SBL@0x60000 / sys@0x80000
$env:BC601_ALLOW_FACTORY_LAYOUT = "1"

Push-Location (Join-Path $root "project")
try {
    scons --board=sf32-oed-epd_bc601 --board_search_path=.. --no-sf-pkg "-j$Jobs"
    $rc = $LASTEXITCODE
} finally {
    Pop-Location
}

if ($rc -ne 0) { Write-Host "BUILD FAILED ($rc)" -ForegroundColor Red; exit $rc }

$out = Join-Path $root "project\build_sf32-oed-epd_bc601_hcpu"
Copy-Item (Join-Path $out "output\main.bin") (Join-Path $PSScriptRoot "release\main.bin") -Force
Copy-Item (Join-Path $out "ftab.bin")        (Join-Path $PSScriptRoot "release\ftab.bin") -Force
if (Test-Path (Join-Path $out "bootloader/output/bootloader.bin")) {
    Copy-Item (Join-Path $out "bootloader/output/bootloader.bin") (Join-Path $PSScriptRoot "release/bootloader.bin") -Force
}

$mb = [math]::Round((Get-Item (Join-Path $PSScriptRoot "release\main.bin")).Length / 1MB, 2)
Write-Host "BUILD OK  ->  release\main.bin ($mb MB)" -ForegroundColor Green
