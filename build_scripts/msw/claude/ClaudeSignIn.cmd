@echo off
rem Opens Claude Code so you can sign in with your Claude account (the Claude bar uses that sign-in).
set "PATH=%USERPROFILE%\.local\bin;%PATH%"
where claude >nul 2>nul
if errorlevel 1 (
    echo Claude Code isn't installed yet. Paste this into PowerShell to install it:
    echo     irm https://claude.ai/install.ps1 ^| iex
    echo Then run this shortcut again.
    pause
    exit /b 1
)
echo Starting Claude Code. Sign in with your Claude account when it asks.
echo When you are signed in, type /exit and close this window.
echo.
claude
