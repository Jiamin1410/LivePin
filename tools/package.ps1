<#
.SYNOPSIS
    Builds, verifies (100% CTest gate), and packages a portable Windows x64 release of LivePin.
.PARAMETER Version
    Semantic release version string (default: "1.0.0").
.PARAMETER IncludeOcrModels
    If set, bundles PP-OCRv4 ONNX models & onnxruntime.dll from %LOCALAPPDATA%\LivePin\models
    into the portable package's `models\` directory for offline plug-and-play deployment.
.PARAMETER SkipBuild
    If set, packages the existing Release build without re-running build.ps1.
#>
param(
    [string]$Version = "",
    [switch]$IncludeOcrModels,
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path

if ([string]::IsNullOrWhiteSpace($Version)) {
    $cmakeText = Get-Content (Join-Path $RepoRoot "CMakeLists.txt") -Raw
    if ($cmakeText -match 'VERSION\s+(\d+\.\d+\.\d+)') {
        $Version = $Matches[1]
    } else {
        throw "Could not auto-detect version from CMakeLists.txt; pass -Version explicitly."
    }
}

# Ensure MinGW & CMake toolchains are on PATH
foreach ($dir in @("C:\Program Files\mingw64\bin", "C:\Program Files\CMake\bin")) {
    if ((Test-Path $dir) -and ($env:PATH -notlike "*$dir*")) {
        $env:PATH = "$dir;" + $env:PATH
    }
}

if (-not $SkipBuild) {
    Write-Host "=== [LivePin Package] Running Release build & 100% CTest gate ==="
    & (Join-Path $PSScriptRoot "build.ps1") -Config Release
    if ($LASTEXITCODE -ne 0) {
        throw "Release build or CTest gate failed; refusing to package."
    }
}

$exePath = Join-Path $RepoRoot "build-release\LivePin.exe"
if (-not (Test-Path $exePath)) {
    throw "Release binary not found at $exePath"
}

# Verify portable executable has zero external MinGW runtime DLL dependencies (e.g. libwinpthread-1.dll)
$objdump = Get-Command objdump.exe -ErrorAction SilentlyContinue
if ($objdump) {
    $dllImports = & $objdump.Source -p $exePath | Select-String "DLL Name:" | ForEach-Object {
        ($_ -split "DLL Name:\s*")[1].Trim()
    }
    $forbidden = $dllImports | Where-Object {
        $_ -match '^(?i)(libwinpthread|libstdc\+\+|libgcc|libssp|libiconv|libintl|msys-)'
    }
    if ($forbidden) {
        throw "Portable check failed: LivePin.exe dynamically links non-system DLL(s): $($forbidden -join ', ')"
    }
    Write-Host "  [OK] Portable DLL import check passed ($($dllImports.Count) Windows system DLLs only)"
}

$suffix = if ($IncludeOcrModels) { "win64-full-ocr" } else { "win64-portable" }
$pkgName = "LivePin-v$Version-$suffix"
$distRoot = Join-Path $RepoRoot "dist"
$stageDir = Join-Path $distRoot $pkgName
$zipPath = Join-Path $distRoot "$pkgName.zip"

if (Test-Path $stageDir) { Remove-Item -Recurse -Force $stageDir }
if (Test-Path $zipPath) { Remove-Item -Force $zipPath }
New-Item -ItemType Directory -Path $stageDir -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $stageDir "tools") -Force | Out-Null

# 1. Core portable executable & documentation
Copy-Item $exePath (Join-Path $stageDir "LivePin.exe") -Force
Copy-Item (Join-Path $RepoRoot "README.md") (Join-Path $stageDir "README.md") -Force
Copy-Item (Join-Path $RepoRoot "CHANGELOG.md") (Join-Path $stageDir "CHANGELOG.md") -Force
if (Test-Path (Join-Path $RepoRoot "LICENSE")) {
    Copy-Item (Join-Path $RepoRoot "LICENSE") (Join-Path $stageDir "LICENSE") -Force
}
Copy-Item (Join-Path $RepoRoot "tools\download_ocr_models.ps1") (Join-Path $stageDir "tools\download_ocr_models.ps1") -Force

# 2. Optional bundled PP-OCRv4 ONNX Runtime assets
if ($IncludeOcrModels) {
    $srcModels = Join-Path $env:LOCALAPPDATA "LivePin\models"
    $dstModels = Join-Path $stageDir "models"
    New-Item -ItemType Directory -Path $dstModels -Force | Out-Null
    $required = @("onnxruntime.dll", "ch_PP-OCRv4_det_infer.onnx", "ch_PP-OCRv4_rec_infer.onnx", "ppocr_keys_v1.txt")
    foreach ($f in $required) {
        $p = Join-Path $srcModels $f
        if (-not (Test-Path $p)) {
            throw "Missing PP-OCRv4 asset '$f' in $srcModels. Run tools\download_ocr_models.ps1 first."
        }
        Copy-Item $p (Join-Path $dstModels $f) -Force
    }
    Write-Host "  [OK] Bundled PP-OCRv4 ONNX models & onnxruntime.dll into models\"
}

# 3. Generate SHA256SUMS.txt manifest inside stage folder
$hashLines = @()
Get-ChildItem -Path $stageDir -Recurse -File | Sort-Object FullName | ForEach-Object {
    $h = (Get-FileHash -Path $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $rel = $_.FullName.Substring($stageDir.Length + 1).Replace('\', '/')
    $hashLines += "$h  $rel"
}
$manifestPath = Join-Path $stageDir "SHA256SUMS.txt"
[System.IO.File]::WriteAllLines($manifestPath, $hashLines, [System.Text.UTF8Encoding]::new($false))

# 4. Compress to portable ZIP
Compress-Archive -Path (Join-Path $stageDir "*") -DestinationPath $zipPath -CompressionLevel Optimal -Force

$zipSizeKB = [math]::Round((Get-Item $zipPath).Length / 1KB, 1)
$zipHash = (Get-FileHash -Path $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
Write-Host ""
Write-Host "=== [LivePin Package] Ready for distribution ==="
Write-Host "  Archive : $zipPath ($zipSizeKB KB)"
Write-Host "  SHA-256 : $zipHash"
