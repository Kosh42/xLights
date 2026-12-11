# Installs Claude Code for the Claude bar, as the user who ran Setup (not as
# administrator). Skipped when it is already installed.
$local = Join-Path $env:USERPROFILE '.local\bin\claude.exe'
if ((Get-Command claude -ErrorAction SilentlyContinue) -or (Test-Path $local)) {
    Write-Host 'Claude Code is already installed.'
    exit 0
}
Write-Host 'Installing Claude Code for the xLights Claude bar. This can take a minute...'
try {
    Invoke-RestMethod https://claude.ai/install.ps1 | Invoke-Expression
    Write-Host ''
    Write-Host 'Claude Code is installed. Sign in from the last page of Setup, or later with the'
    Write-Host '"Sign in to Claude Code" shortcut in the xLights Start menu folder.'
    Start-Sleep -Seconds 3
} catch {
    Write-Host "Claude Code could not be installed: $_"
    Write-Host 'You can install it later by pasting this into PowerShell:'
    Write-Host '    irm https://claude.ai/install.ps1 | iex'
    Read-Host 'Press Enter to continue'
}
exit 0
