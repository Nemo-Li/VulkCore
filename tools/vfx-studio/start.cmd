@echo off
setlocal
pushd "%~dp0" || exit /b 1
where node.exe >nul 2>&1 || goto :missing_node
where npm.cmd >nul 2>&1 || goto :missing_node

if not exist "node_modules\.bin\vite.cmd" (
    echo Installing VulkCore effect editor dependencies...
    call npm.cmd ci --include=dev --no-audit --no-fund || goto :failed
)

echo Keep this window open while using the effect editor.
call npm.cmd run dev -- --open || goto :failed
popd
exit /b 0

:missing_node
echo Install Node.js 22 or newer with npm, then restart the editor.
:failed
popd
pause
exit /b 1
