param(
    [ValidateSet("Debug", "Release", "All")]
    [string]$Config = "Release"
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

$ConfigsToTest = if ($Config -eq "All") { @("Debug", "Release") } else { @($Config) }

foreach ($BuildType in $ConfigsToTest) {
    $BuildDir = Join-Path $RepoRoot ("build-" + $BuildType.ToLowerInvariant())
    if (-not (Test-Path $BuildDir)) {
        throw "Build directory '$BuildDir' does not exist. Run tools\build.ps1 -Config $BuildType first."
    }

    Write-Host "=== [LivePin CTest] Running test suite ($BuildType) ===" -ForegroundColor Cyan
    & ctest --test-dir $BuildDir --output-on-failure
    if ($LASTEXITCODE -ne 0) {
        throw "CTest suite failed for $BuildType (exit code $LASTEXITCODE)"
    }
}

Write-Host "=== [LivePin CTest] 100% tests passed ===" -ForegroundColor Green
