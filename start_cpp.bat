@echo off
setlocal
set "ROOT=%~dp0"
if exist "%ROOT%dist\MangaLore\MangaLore.exe" (
    start "" "%ROOT%dist\MangaLore\MangaLore.exe"
) else if exist "%ROOT%cpp\build\MangaLore.exe" (
    start "" "%ROOT%cpp\build\MangaLore.exe"
) else (
    echo [MangaLore] Building native Windows desktop app...
    cmake -S "%ROOT%cpp" -B "%ROOT%cpp\build" -G Ninja -DCMAKE_BUILD_TYPE=Release
    if errorlevel 1 ( pause & exit /b 1 )
    cmake --build "%ROOT%cpp\build"
    if errorlevel 1 ( pause & exit /b 1 )
    powershell -ExecutionPolicy Bypass -File "%ROOT%cpp\package_portable.ps1"
    start "" "%ROOT%dist\MangaLore\MangaLore.exe"
)
endlocal
