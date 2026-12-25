# Tests install.ps1 on a made-up game folder inside build. It never touches the real one.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$script = Join-Path $root 'install.ps1'
$asi = Join-Path $root 'build\Release\ExitGame.asi'
$game = Join-Path $root 'build\fake game'
$script:pass = 0; $script:total = 0
function Test-That([bool]$ok, [string]$what) {
    $script:total++
    if ($ok) { $script:pass++ }
    Write-Host "  $(if ($ok) { 'PASS' } else { 'FAIL' })  $what"
}
function Invoke-Install([hashtable]$more = @{}) {
    try { return (& $script -Game $game -Asi $asi @more 6>&1 | Out-String) } catch { return "THROWN $_" }
}
function New-Game([bool]$vise) {
    if (Test-Path $game) { Remove-Item $game -Recurse -Force }
    New-Item -ItemType Directory "$game\mods" | Out-Null
    Set-Content "$game\mods\ViceHook.dll" 'x'; Set-Content "$game\mods\Other.asi" 'x'
    if ($vise) {
        New-Item -ItemType Directory "$game\plugins" | Out-Null
        Set-Content "$game\vise_core.dll" 'x'; Set-Content "$game\plugins\other.asi" 'x'
        Set-Content "$game\plugins\vise-menu-settings.json" '{ "ui": { "pause_quit_row": false } }'
    }
}
function Read-Bytes([string]$file) { [Convert]::ToBase64String([IO.File]::ReadAllBytes($file)) }
$bytes = Read-Bytes $asi
function Test-Copy([string]$where) { (Test-Path "$game\$where\ExitGame.asi") -and (Read-Bytes "$game\$where\ExitGame.asi") -eq $bytes }

New-Game $true
$out = Invoke-Install
Test-That ((Test-Copy mods) -and (Test-Copy plugins)) 'with VISE: both copies'
Test-That ($out -notmatch 'WARNING|Backup|Skipped') 'nothing to warn about, nothing to back up'
Set-Content "$game\mods\ExitGame.asi" 'old'
Set-Content "$game\plugins\vise-menu-settings.json" '{ "ui": { "pause_quit_row": true } }'
Set-Content "$game\mods\larp_exit_game.dll" 'x'
$out = Invoke-Install
$backup = @(Get-ChildItem "$game\ExitGame-backup" -Recurse -File)
Test-That ($backup.Count -eq 2 -and @($backup | Where-Object { (Get-Content $_.FullName -TotalCount 1) -eq 'old' }).Count -eq 1) 'again: the files that were there are backed up outside mods and plugins'
Test-That ((Test-Copy mods) -and @(Get-ChildItem "$game\mods", "$game\plugins" -Filter 'ExitGame*').Count -eq 2) 'and replaced, with nothing extra left in mods or plugins'
Test-That ($out -match "VISE's own quit button is on" -and $out -match 'larp_exit_game.dll is still in mods') 'warns about the other two exit buttons'
Test-That ((Test-Path "$game\mods\larp_exit_game.dll") -and (Get-Content "$game\plugins\vise-menu-settings.json" -Raw) -match 'true') 'and changes neither'
$out = Invoke-Install @{ Uninstall = $true }
Test-That (-not (Test-Path "$game\mods\ExitGame.asi") -and -not (Test-Path "$game\plugins\ExitGame.asi")) '-Uninstall removes both copies'
Test-That (@(Get-ChildItem "$game\mods", "$game\plugins" -File).Count -eq 5) 'and nothing else'
Test-That ((Invoke-Install @{ Uninstall = $true }) -match 'Not there') '-Uninstall twice is safe'

New-Game $false
$out = Invoke-Install
Test-That ((Test-Copy mods) -and -not (Test-Path "$game\plugins") -and $out -match 'VISE is not installed') 'without VISE: only the mods copy, and it says so'
Remove-Item "$game\mods\ViceHook.dll", "$game\mods\ExitGame.asi"
Test-That ((Invoke-Install) -match 'THROWN Neither' -and -not (Test-Path "$game\mods\ExitGame.asi")) 'without ViceHook and VISE: refuses'

New-Game $true
Copy-Item "$env:SystemRoot\System32\PING.EXE" "$game\vodka.exe"  # a harmless program with the game's file name
$fake = Start-Process "$game\vodka.exe" '-n 30 127.0.0.1' -PassThru -WindowStyle Hidden
try {
    Start-Sleep -Milliseconds 300
    Test-That (-not $fake.HasExited -and (Invoke-Install) -match 'THROWN The game is running' -and -not (Test-Path "$game\mods\ExitGame.asi")) 'while vodka.exe runs: refuses, copies nothing'
    Test-That ((Invoke-Install @{ Uninstall = $true }) -match 'THROWN The game is running') 'while vodka.exe runs: -Uninstall refuses too'
} finally {
    if (-not $fake.HasExited) { $fake.Kill(); $fake.WaitForExit() }
}
Remove-Item $game -Recurse -Force
Write-Host "$(if ($script:pass -eq $script:total) { 'PASS' } else { 'FAIL' }) $($script:pass) of $($script:total)"
exit [int]($script:pass -ne $script:total)
