# Exit Game 1.0

**Download:** the zip is on the [Releases page](https://github.com/Nemilosu-Kazzak/gta6-exit-game/releases).

For **GTA VI**, offline story mode only. Tested only on VODKA, on one PC. Back up your saves
before you try any mod.

Adds an "Exit Game" button to the main list of the pause menu, below Settings. One press
closes the game.

**It does not save first.** Anything since your last save or autosave can be lost.

## What it needs

- **VISE** (tested with 0.9.10), or without VISE: **ViceHook** 0.28.1 or newer (tested with 0.29.2).
- If you use Homestead without VISE: Homestead 0.4.0 or newer.

## Install

1. Close the game.
2. With ViceHook: copy `ExitGame.asi` to the `mods` folder (on VODKA, `%LOCALAPPDATA%\VODKA\mods`).
3. With VISE: copy the same file to the `plugins` folder too (`%LOCALAPPDATA%\VODKA\plugins`).

To remove it, close the game and delete those files.

## Good to know

- Don't use it together with VISE's own "Pause Menu: Quit Game" or with `larp_exit_game.dll`.
- **ViceHook 0.33 without VISE:** ViceHook uses one of the same game functions there, so the button may not appear.
- Without VISE, another mod that changes the pause menu can get there first. Then no button is added.
- No button? Look for `[ExitGame]` in `vise.log` (with VISE) or `mods\ViceHook.log` (without).

## Building it yourself

You need Windows, Visual Studio 2022 with C++ and CMake 3.21 or newer. Run `build.cmd`: it builds the mod and runs its tests
without the game. `install.ps1` copies the result, `build\Release\ExitGame.asi`, to the game.

## Credits and licences

The mod is under the [MIT licence](LICENSE) and was written with the help of Claude Code. It uses, each under its own licence
(the texts are in the same folders):

- [ViceHook](https://github.com/0x000NULL/vicehook)'s headers by Ethan Aldrich (MIT): `sdk/vicehook-0.29.2`
- [VISE](https://github.com/letilav0/VISE)'s plugin header by letilav0 (MIT): `sdk/vise-0.9.10`
- mod-sdk by the keywright authors (MIT): `third_party/keywright`, and the way the button is added without VISE

This is an unofficial fan project. It is not connected to Rockstar Games or Take-Two and contains no game files.
