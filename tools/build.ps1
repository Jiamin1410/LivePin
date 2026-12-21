param(
    [ValidateSet("Debug", "Release", "All")]
    [string]$Config = "All",

    [switch]$Clean,
    [switch]$SkipTests
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot

function Get-ShortPathIfExists([string]$PathToResolve) {
    if (-not (Test-Path $PathToResolve)) {
        return $null
    }
    $fso = New-Object -ComObject Scripting.FileSystemObject
    return $fso.GetFolder($PathToResolve).ShortPath
}

$MingwDir = Get-ShortPathIfExists "C:\Program Files\mingw64\bin"
$CmakeDir = Get-ShortPathIfExists "C:\Program Files\CMake\bin"

if ($MingwDir) { $env:PATH = "$MingwDir;$env:PATH" }
if ($CmakeDir) { $env:PATH = "$CmakeDir;$env:PATH" }

if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    throw "cmake.exe not found in PATH or C:\Program Files\CMake\bin"
}
if (-not (Get-Command g++ -ErrorAction SilentlyContinue)) {
    throw "g++.exe not found in PATH or C:\Program Files\mingw64\bin"
}

$ConfigsToBuild = if ($Config -eq "All") { @("Debug", "Release") } else { @($Config) }
$Jobs = [Math]::Max(2, [Environment]::ProcessorCount)

foreach ($BuildType in $ConfigsToBuild) {
    $BuildDir = Join-Path $RepoRoot ("build-" + $BuildType.ToLowerInvariant())
    Write-Host "=== [LivePin Build] Configuration: $BuildType -> $BuildDir ===" -ForegroundColor Cyan

    if ($Clean -and (Test-Path $BuildDir)) {
        Remove-Item -Recurse -Force $BuildDir
    }

    & cmake -S $RepoRoot -B $BuildDir -G "MinGW Makefiles" `
        "-DCMAKE_BUILD_TYPE=$BuildType" `
        "-DLIVEPIN_BUILD_TESTS=ON" `
        "-DLIVEPIN_WARNINGS_AS_ERRORS=ON"
    if ($LASTEXITCODE -ne 0) {
        throw "CMake configure failed for $BuildType (exit code $LASTEXITCODE)"
    }

    & cmake --build $BuildDir --parallel $Jobs
    if ($LASTEXITCODE -ne 0) {
        throw "CMake build failed for $BuildType (exit code $LASTEXITCODE)"
    }

    $ExePath = Join-Path $BuildDir "LivePin.exe"
    if (Test-Path $ExePath) {
        $SizeKB = [Math]::Round((Get-Item $ExePath).Length / 1KB, 1)
        Write-Host "    Artifact: $ExePath ($SizeKB KB)" -ForegroundColor Green
    }

    if (-not $SkipTests) {
        & (Join-Path $PSScriptRoot "test.ps1") -Config $BuildType
        if ($LASTEXITCODE -ne 0) {
            throw "CTest verification failed for $BuildType"
        }
    }
}

Write-Host "=== [LivePin Build] All requested configurations succeeded with 0 warnings ===" -ForegroundColor Green
