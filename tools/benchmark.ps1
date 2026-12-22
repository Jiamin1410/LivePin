<#
.SYNOPSIS
    Measures reproducible real-world performance metrics for LivePin Release binary:
    executable size, idle memory (Private/Working Set), idle CPU, selector wakeup latency,
    and offline OCR benchmark accuracy.
#>
param(
    [int]$SelectorCycles = 10,
    [int]$IdleSampleMs = 4000
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$ExePath = Join-Path $RepoRoot "build-release\LivePin.exe"
$OcrTest = Join-Path $RepoRoot "build-release\test_ocr_accuracy.exe"

if (-not (Test-Path $ExePath)) {
    throw "Release binary not found at $ExePath. Run tools\build.ps1 -Config Release first."
}

$exeSizeKB = [math]::Round((Get-Item $ExePath).Length / 1KB, 1)

# 1. Measure real idle memory & CPU in tray mode (isolated temporary config)
$tmpDir = Join-Path $env:TEMP ("LivePin_Bench_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tmpDir -Force | Out-Null
$tmpCfg = Join-Path $tmpDir "config.json"

$proc = Start-Process -FilePath $ExePath -ArgumentList @(
    "--allow-multi-instance",
    "--config", $tmpCfg,
    "--smoke-test-ms", ($IdleSampleMs + 2500)
) -PassThru

Start-Sleep -Milliseconds 2000
$cpu0 = $proc.TotalProcessorTime.TotalMilliseconds
Start-Sleep -Milliseconds $IdleSampleMs
$proc.Refresh()
$cpu1 = $proc.TotalProcessorTime.TotalMilliseconds
$wsMB = [math]::Round($proc.WorkingSet64 / 1MB, 2)
$privMB = [math]::Round($proc.PrivateMemorySize64 / 1MB, 2)
$idleCpuPct = [math]::Round((($cpu1 - $cpu0) / ($IdleSampleMs * [Environment]::ProcessorCount)) * 100.0, 2)
$proc.WaitForExit(10000) | Out-Null

# 2. Measure real selector wakeup latency & handle stability via built-in benchmark flag
$benchLog = Join-Path $tmpDir "logs\livepin.log"
Remove-Item $benchLog -ErrorAction SilentlyContinue
$bproc = Start-Process -FilePath $ExePath -ArgumentList @(
    "--allow-multi-instance",
    "--config", $tmpCfg,
    "--benchmark-selector", $SelectorCycles,
    "--smoke-test-ms", 1500
) -Wait -PassThru

$selectorLine = ""
if (Test-Path $benchLog) {
    $match = Select-String -Path $benchLog -Pattern "Selector .* cycles:" | Select-Object -Last 1
    if ($match) { $selectorLine = $match.Line }
}

# 3. Run OCR accuracy benchmark if available
$ocrSummary = ""
if (Test-Path $OcrTest) {
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $ocrOut = & $OcrTest 2>&1 | Out-String
    $ocrExit = $LASTEXITCODE
    $ErrorActionPreference = $prevEap
    $m = [regex]::Match($ocrOut, '===\s*Summary:\s*([^\r\n]+?)\s*===')
    if ($m.Success) {
        $ocrSummary = $m.Groups[1].Value.Trim()
        if ($ocrExit -ne 0) { $ocrSummary += " (partial / models missing)" }
    }
}

Remove-Item -Recurse -Force $tmpDir -ErrorAction SilentlyContinue

Write-Host ""
Write-Host "=== LivePin Real Performance Benchmark ===" -ForegroundColor Cyan
Write-Host "  Release Binary Size  : $exeSizeKB KB"
Write-Host "  Idle Working Set     : $wsMB MB (Private: $privMB MB)"
Write-Host "  Idle CPU (${IdleSampleMs}ms avg) : $idleCpuPct%"
if ($selectorLine) { Write-Host "  Selector Wakeup      : $selectorLine" }
if ($ocrSummary)   { Write-Host "  Offline OCR (18-set) : $ocrSummary" }
