# Builds the plugin (Release) and packages it into dist\LandscapizeSetup-<version>.exe.
# Needs: Visual Studio 2022 (C++), CMake, VEGAS Pro (for the extension) and Inno Setup 6
#   winget install JRSoftware.InnoSetup
# The version comes from LZ_VERSION_MAJOR/MINOR in src\Landscapize.cpp.

param(
    [switch]$SkipBuild   # package the existing build\ output without rebuilding
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$build = Join-Path $root 'build'

function Find-Iscc {
    $cmd = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $keys = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1',
            'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1',
            'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Inno Setup 6_is1'
    foreach ($k in $keys) {
        $loc = (Get-ItemProperty $k -ErrorAction SilentlyContinue).InstallLocation
        if ($loc -and (Test-Path (Join-Path $loc 'ISCC.exe'))) { return Join-Path $loc 'ISCC.exe' }
    }
    throw 'Inno Setup 6 not found. Install it with: winget install JRSoftware.InnoSetup'
}

# --- Version
$src = Get-Content (Join-Path $root 'src\Landscapize.cpp') -Raw
$major = [regex]::Match($src, '#define\s+LZ_VERSION_MAJOR\s+(\d+)').Groups[1].Value
$minor = [regex]::Match($src, '#define\s+LZ_VERSION_MINOR\s+(\d+)').Groups[1].Value
if (-not $major -or -not $minor) { throw 'Could not read LZ_VERSION_MAJOR/MINOR from src\Landscapize.cpp' }
$version = "$major.$minor"

# --- Build
if (-not $SkipBuild) {
    if (-not (Test-Path (Join-Path $build 'CMakeCache.txt'))) {
        cmake -S $root -B $build -G 'Visual Studio 17 2022' -A x64
        if ($LASTEXITCODE) { throw 'CMake configure failed' }
    }
    cmake --build $build --config Release
    if ($LASTEXITCODE) { throw 'Build failed' }
}

$required = 'build\Landscapize.ofx.bundle\Contents\Win64\Landscapize.ofx',
            'build\extension\Landscapize.VegasExtension.dll'
foreach ($f in $required) {
    if (-not (Test-Path (Join-Path $root $f))) {
        throw "Missing $f. (The extension needs VEGAS Pro installed on this PC when CMake configures.)"
    }
}
$ref = Select-String -Path (Join-Path $build 'CMakeCache.txt') -Pattern '^VEGAS_SCRIPT_DLL:FILEPATH=(.*)$'
if ($ref) { Write-Host "Extension built against $($ref.Matches[0].Groups[1].Value) (works with that VEGAS version and newer)" }

# --- Package
$iscc = Find-Iscc
& $iscc /Qp "/DAppVersion=$version" (Join-Path $root 'installer\Landscapize.iss')
if ($LASTEXITCODE) { throw 'Inno Setup compile failed' }

$out = Join-Path $root "dist\LandscapizeSetup-$version.exe"
Write-Host "`nInstaller: $out"
