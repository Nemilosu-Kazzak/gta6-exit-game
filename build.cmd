@echo off
rem Builds ExitGame.asi and tests it with a fake VISE and a fake ViceHook, without the game. Copies nothing to the game.
setlocal
cd /d "%~dp0"
set "CMAKE=cmake"
where cmake >nul 2>nul || set "CMAKE=%ProgramFiles%\CMake\bin\cmake.exe"
"%CMAKE%" -S . -B build -G "Visual Studio 17 2022" -A x64 || exit /b 1
"%CMAKE%" --build build --config Release || exit /b 1
echo.
echo === The mod, with a fake VISE and a fake ViceHook ===
build\Release\exitgame_test.exe build || exit /b 1
echo.
echo === install.ps1, on a made-up folder ===
powershell -NoProfile -ExecutionPolicy Bypass -File test\install_test.ps1 || exit /b 1
echo.
echo === Entry points ===
for %%E in (vise_plugin_init vise_plugin_shutdown ViceHookOnLoad) do (
  findstr /m /c:"%%E" build\Release\ExitGame.asi >nul || (echo MISSING %%E & exit /b 1)
  echo   %%E: found
)
echo.
echo Done: build\Release\ExitGame.asi
