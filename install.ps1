# Installs the built Landscapize plugin into the system OFX plugin folder
# (C:\Program Files\Common Files\OFX\Plugins), where VEGAS Pro looks for OFX plugins.
# Close VEGAS Pro first. Re-launches itself elevated if needed (UAC prompt).

$ErrorActionPreference = 'Stop'
$src = Join-Path $PSScriptRoot 'build\Landscapize.ofx.bundle'
$destRoot = Join-Path $env:CommonProgramFiles 'OFX\Plugins'
$dest = Join-Path $destRoot 'Landscapize.ofx.bundle'

if (-not (Test-Path (Join-Path $src 'Contents\Win64\Landscapize.ofx'))) {
    throw "Plugin not built. Run: cmake -S . -B build -A x64; cmake --build build --config Release"
}

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    $shell = (Get-Process -Id $PID).Path
    Start-Process $shell -Verb RunAs -Wait -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"")
    exit
}

if (Get-Process -Name 'vegas*' -ErrorAction SilentlyContinue) {
    Write-Warning 'VEGAS Pro is running - close it first, otherwise the plugin file is locked.'
}
New-Item -ItemType Directory -Force $destRoot | Out-Null
Copy-Item -Recurse -Force $src $destRoot
Write-Host "Installed to $dest"

# Application extension (auto-fits Pan/Crop). One DLL serves all VEGAS versions.
$ext = Join-Path $PSScriptRoot 'build\extension\Landscapize.VegasExtension.dll'
if (Test-Path $ext) {
    $extDir = Join-Path $env:ProgramData 'VEGAS Pro\Application Extensions'
    New-Item -ItemType Directory -Force $extDir | Out-Null
    Copy-Item -Force $ext $extDir
    Write-Host "Extension installed to $extDir"
} else {
    Write-Warning "Extension not built ($ext) - skipped."
}

# Helper script: appears in VEGAS under Tools > Scripting.
$script = Join-Path $PSScriptRoot 'scripts\Landscapize Selected Events.cs'
Get-ChildItem (Join-Path $env:ProgramFiles 'VEGAS') -Directory -Filter 'VEGAS Pro*' -ErrorAction SilentlyContinue |
    ForEach-Object {
        $menu = Join-Path $_.FullName 'Script Menu'
        if (Test-Path $menu) {
            Copy-Item -Force $script $menu
            Write-Host "Script installed to $menu"
        }
    }
Start-Sleep -Seconds 2
