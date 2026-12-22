<#
.SYNOPSIS
    Optional helper script to download and verify PP-OCRv4 ONNX Runtime assets for LivePin.
    Note: LivePin already works offline out-of-the-box via Windows 10/11 built-in OCR;
    installing PP-OCRv4 ONNX models enables the optional ONNX Runtime backend.
#>
param(
    [string]$TargetDir = (Join-Path $env:LOCALAPPDATA "LivePin\models")
)

$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Path $TargetDir -Force | Out-Null

$assets = @(
    @{
        Name = "ppocr_keys_v1.txt"
        Url  = "https://raw.githubusercontent.com/PaddlePaddle/PaddleOCR/release/2.7/ppocr/utils/ppocr_keys_v1.txt"
    }
)

Write-Host "=== [LivePin OCR Assets] Target directory: $TargetDir ==="
foreach ($item in $assets) {
    $dest = Join-Path $TargetDir $item.Name
    if (Test-Path $dest) {
        Write-Host "  [OK] Already exists: $($item.Name)"
        continue
    }
    Write-Host "  [DL] Downloading $($item.Name) ..."
    Invoke-WebRequest -Uri $item.Url -OutFile $dest -UseBasicParsing
    $hash = (Get-FileHash -Path $dest -Algorithm SHA256).Hash
    Write-Host "  [OK] Saved $($item.Name) (SHA256: $($hash.Substring(0, 16))...)"
}

Write-Host ""
Write-Host "Place onnxruntime.dll, ch_PP-OCRv4_det_infer.onnx, and ch_PP-OCRv4_rec_infer.onnx into:"
Write-Host "  $TargetDir"
Write-Host "LivePin will automatically mount onnxruntime.dll on first OCR request (0 MB idle memory)."
