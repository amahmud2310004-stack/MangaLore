@echo off
setlocal
set "ROOT=%~dp0"
if exist "%ROOT%dist\MangaLore\MangaLore.exe" (
    start "" "%ROOT%dist\MangaLore\MangaLore.exe"
) else if exist "%ROOT%cpp\build\MangaLore.exe" (
    start "" "%ROOT%cpp\build\MangaLore.exe"
) else (
    echo MangaLore.exe not found. Build with: cmake -S cpp -B cpp/build -G Ninja -DCMAKE_BUILD_TYPE=Release ^&^& cmake --build cpp/build
    pause
)
endlocal
