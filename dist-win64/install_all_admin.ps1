#Requires -Version 5.1
$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

$currentPrincipal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $currentPrincipal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host "[Info] Requesting Administrator privileges..." -ForegroundColor Cyan
    $argList = "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`""
    Start-Process powershell.exe -Verb RunAs -ArgumentList $argList
    exit 0
}

Set-Location -LiteralPath $PSScriptRoot

Write-Host "=============================================================" -ForegroundColor Cyan
Write-Host "  TJCap v3.0.1 驅動、ADB 與虛擬擷取卡安裝程式" -ForegroundColor Cyan
Write-Host "=============================================================" -ForegroundColor Cyan

if (-not (Test-Path ".\ios_vcam_driver_setup.exe") -or -not (Test-Path ".\ios_vcam_dshow.dll")) {
    Write-Host "[錯誤] 找不到 ios_vcam_driver_setup.exe 或 ios_vcam_dshow.dll，請先完整解壓縮程式目錄。" -ForegroundColor Red
    Read-Host "按 Enter 鍵離開"
    exit 1
}

& ".\ios_vcam_driver_setup.exe" --install
$exitCode = $LASTEXITCODE

Write-Host ""
if ($exitCode -eq 0) {
    Write-Host "[完成] 虛擬擷取卡、驅動與 ADB 服務已設定完成。" -ForegroundColor Green
    Write-Host "  1. 執行 'TJCap.exe' 啟動擷取（可自由選擇 iOS 或 Android 模式）" -ForegroundColor White
    Write-Host "  2. 於 OBS / Discord 選擇 'TJCap (Video)' 與 'TJCap (Audio)'" -ForegroundColor White
} else {
    Write-Host "[警告] 設定工具回傳代碼 $exitCode，請檢查上方訊息。" -ForegroundColor Yellow
}

Write-Host ""
Read-Host "按 Enter 鍵關閉視窗"
