# Puts ExitGame.asi in the game's mods folder and, if VISE is installed, in its plugins folder. Run ONLY when the user
# asks, with the game closed. -Uninstall removes those two files and nothing else.
param(
    [string]$Game = (Join-Path $env:LOCALAPPDATA 'VODKA'),
    [string]$Asi = (Join-Path $PSScriptRoot 'build\Release\ExitGame.asi'),
    [switch]$Uninstall
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Game -PathType Container)) { throw "There is no folder $Game." }
$Game = (Resolve-Path -LiteralPath $Game).ProviderPath.TrimEnd('\')

# A vodka.exe whose path can't be read counts as this one
$running = @(Get-Process -Name vodka -ErrorAction SilentlyContinue |
    Where-Object { -not $_.Path -or $_.Path -eq (Join-Path $Game 'vodka.exe') })
if ($running.Count) { throw 'The game is running (vodka.exe). Close it first. Nothing was changed.' }

$mods = Join-Path $Game 'mods'
$plugins = Join-Path $Game 'plugins'
$modsCopy = Join-Path $mods 'ExitGame.asi'
$pluginsCopy = Join-Path $plugins 'ExitGame.asi'

if ($Uninstall) {
    foreach ($file in $modsCopy, $pluginsCopy) {
        if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file; Write-Host "Removed: $file" }
        else { Write-Host "Not there: $file" }
    }
    return
}

if (-not (Test-Path -LiteralPath $Asi)) { throw "$Asi does not exist. Build it first with build.cmd." }
$hasViceHook = Test-Path -LiteralPath (Join-Path $mods 'ViceHook.dll')
$hasVise = (Test-Path -LiteralPath (Join-Path $Game 'vise_core.dll')) -and (Test-Path -LiteralPath $plugins)
$targets = @()
if ($hasViceHook) { $targets += $modsCopy } else { Write-Host "Skipped the mods copy: there is no ViceHook.dll in $mods." }
if ($hasVise) { $targets += $pluginsCopy } else { Write-Host 'Skipped the plugins copy: VISE is not installed. Run this again if you install it.' }
if (-not $targets.Count) { throw "Neither ViceHook nor VISE is in $Game. Nothing was changed." }

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss-fff'
foreach ($file in $targets) {
    if (Test-Path -LiteralPath $file) {
        $folder = Join-Path $Game "ExitGame-backup\$stamp\$(Split-Path (Split-Path $file) -Leaf)"
        New-Item -ItemType Directory -Force -Path $folder | Out-Null
        Copy-Item -LiteralPath $file -Destination $folder
        Write-Host "Backup: $folder\ExitGame.asi"
    }
    try { Copy-Item -LiteralPath $Asi -Destination $file -Force }
    catch { throw "Could not write $file ($($_.Exception.Message)). The install is not complete: fix that and run this again." }
    Write-Host "Installed: $file"
}

# Other exit buttons: said, never changed
$settings = Join-Path $plugins 'vise-menu-settings.json'
if ($hasVise -and (Test-Path -LiteralPath $settings)) {
    try { $quitRow = (Get-Content -LiteralPath $settings -Raw | ConvertFrom-Json).ui.pause_quit_row }
    catch { $quitRow = $false; Write-Host "WARNING: could not read $settings, so VISE's own quit button was not checked." }
    if ($quitRow -eq $true) { Write-Host "WARNING: VISE's own quit button is on too. Turn it off: F5 > Settings > Pause Menu: Quit Game." }
}
if (Test-Path -LiteralPath (Join-Path $mods 'larp_exit_game.dll')) {
    Write-Host 'WARNING: larp_exit_game.dll is still in mods. It changes the same menu: switch it off or move it out.'
}
Write-Host 'To remove the mod: install.ps1 -Uninstall'
