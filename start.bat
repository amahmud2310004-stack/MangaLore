@echo off
setlocal
set "ROOT=%~dp0"

echo ================================================
echo   Koma Voice - Emotional Manga Voice Reader
echo ================================================

rem Ensure env files exist on first run
if not exist "%ROOT%backend\.env" (
    if exist "%ROOT%backend\.env.example" (
        copy /Y "%ROOT%backend\.env.example" "%ROOT%backend\.env" >nul
        echo [setup] Created backend\.env from .env.example
    )
)
if not exist "%ROOT%frontend\.env.local" (
    if exist "%ROOT%frontend\.env.example" (
        copy /Y "%ROOT%frontend\.env.example" "%ROOT%frontend\.env.local" >nul
        echo [setup] Created frontend\.env.local from .env.example
    )
)

rem Verify virtual environment and node_modules
if not exist "%ROOT%backend\.venv\Scripts\python.exe" (
    echo [error] Missing backend\.venv. Run setup in README.md first.
    pause
    exit /b 1
)
if not exist "%ROOT%frontend\node_modules" (
    echo [setup] Installing frontend dependencies...
    pushd "%ROOT%frontend"
    call npm install
    popd
)

echo [start] Launching FastAPI backend on http://localhost:8000 ...
start "Koma Voice - Backend (8000)" /D "%ROOT%backend" cmd /k ".venv\Scripts\python.exe -m uvicorn main:app --reload --port 8000"

echo [start] Launching Next.js frontend on http://localhost:3000 ...
start "Koma Voice - Frontend (3000)" /D "%ROOT%frontend" cmd /k "npm run dev"

echo [wait]  Waiting for servers to come online...
for /L %%i in (1,1,15) do (
    timeout /t 1 /nobreak >nul
    curl -sf http://localhost:3000 >nul 2>&1 && curl -sf http://localhost:8000/api/health >nul 2>&1 && goto :ready
)

:ready
echo [open]  Opening http://localhost:3000 in your browser...
start "" "http://localhost:3000"
echo.
echo Both servers are running in separate windows.
echo Close those two terminal windows to stop the app.
timeout /t 3 /nobreak >nul
endlocal
