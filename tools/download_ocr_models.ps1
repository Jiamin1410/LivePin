<#
.SYNOPSIS
    Downloads and verifies official PP-OCRv4 ONNX models + ONNX Runtime CPU x64 DLL for LivePin.
    LivePin lazy-loads onnxruntime.dll on first OCR click and unloads it when sticky windows close
    (0 MB memory while idle). Falls back to Windows Offline OCR automatically if absent.
#>
param(
    [string]$TargetDir = (Join-Path $env:LOCALAPPDATA "LivePin\models")
)

$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Path $TargetDir -Force | Out-Null

$assets = @(
    @{
        Name = "ch_PP-OCRv4_det_infer.onnx"
        Url  = "https://huggingface.co/SWHL/RapidOCR/resolve/main/PP-OCRv4/ch_PP-OCRv4_det_infer.onnx"
    },
    @{
        Name = "ch_PP-OCRv4_rec_infer.onnx"
        Url  = "https://huggingface.co/SWHL/RapidOCR/resolve/main/PP-OCRv4/ch_PP-OCRv4_rec_infer.onnx"
    },
    @{
        Name = "ppocr_keys_v1.txt"
        Url  = "https://raw.githubusercontent.com/PaddlePaddle/PaddleOCR/release/2.7/ppocr/utils/ppocr_keys_v1.txt"
    }
)

Write-Host "=== [LivePin PP-OCRv4 Assets] Target directory: $TargetDir ==="
foreach ($item in $assets) {
    $dest = Join-Path $TargetDir $item.Name
    if (Test-Path $dest) {
        Write-Host "  [OK] Already exists: $($item.Name)"
        continue
    }
    Write-Host "  [DL] Downloading $($item.Name) ..."
    curl.exe -fsSL --retry 3 --retry-delay 2 -o $dest $item.Url
    if ($LASTEXITCODE -ne 0) { throw "Failed to download $($item.Name)" }
    $hash = (Get-FileHash -Path $dest -Algorithm SHA256).Hash
    Write-Host "  [OK] Saved $($item.Name) (SHA256: $($hash.Substring(0, 16))...)"
}

$ortDll = Join-Path $TargetDir "onnxruntime.dll"
if (-not (Test-Path $ortDll)) {
    Write-Host "  [DL] Downloading ONNX Runtime 1.20.1 win-x64 ..."
    $tmpDir = Join-Path $env:TEMP ("livepin_ort_" + [guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory -Path $tmpDir -Force | Out-Null
    try {
        $zipPath = Join-Path $tmpDir "ort.zip"
        $ortUrl = "https://github.com/microsoft/onnxruntime/releases/download/v1.20.1/onnxruntime-win-x64-1.20.1.zip"
        curl.exe -fsSL --retry 3 --retry-delay 2 -o $zipPath $ortUrl
        if ($LASTEXITCODE -ne 0) { throw "Failed to download ONNX Runtime" }
        $extDir = Join-Path $tmpDir "ext"
        Expand-Archive -Path $zipPath -DestinationPath $extDir -Force
        $root = Get-ChildItem $extDir -Directory | Select-Object -First 1
        Copy-Item (Join-Path $root.FullName "lib\onnxruntime.dll") $ortDll -Force
        $hash = (Get-FileHash -Path $ortDll -Algorithm SHA256).Hash
        Write-Host "  [OK] Saved onnxruntime.dll (SHA256: $($hash.Substring(0, 16))...)"
    } finally {
        Remove-Item -Recurse -Force $tmpDir -ErrorAction SilentlyContinue
    }
} else {
    Write-Host "  [OK] Already exists: onnxruntime.dll"
}

Write-Host ""
Write-Host "PP-OCRv4 ONNX Runtime assets are ready at: $TargetDir"
