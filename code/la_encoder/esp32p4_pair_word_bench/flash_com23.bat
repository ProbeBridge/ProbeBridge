@echo off
setlocal

set "SCRIPT_DIR=%~dp0"
cd /d "%SCRIPT_DIR%"

python "%SCRIPT_DIR%flash_pair_word_bench.py" -p COM23
if errorlevel 1 (
    echo.
    echo Flash failed.
    exit /b 1
)

echo.
echo Flash complete.
exit /b 0
