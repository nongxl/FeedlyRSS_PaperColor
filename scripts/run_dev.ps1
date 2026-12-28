# PaperFeed Server Local Development Runner (PowerShell)
$ErrorActionPreference = "Stop"

Write-Host "===> Starting PaperFeed Development Server..." -ForegroundColor Cyan

$serverDir = Join-Path $PSScriptRoot "..\server"
Set-Location $serverDir

if (-not (Test-Path ".venv")) {
    Write-Host "Creating virtual environment in server/.venv..." -ForegroundColor Yellow
    python -m venv .venv
}

Write-Host "Activating virtual environment..." -ForegroundColor Yellow
& ".\.venv\Scripts\Activate.ps1"

Write-Host "Ensuring dependencies are installed..." -ForegroundColor Yellow
pip install -e .

$configExample = Join-Path $PSScriptRoot "..\config\config.example.yaml"
$configActual = Join-Path $PSScriptRoot "..\config\config.yaml"
if (-not (Test-Path $configActual)) {
    Write-Host "Copying config.example.yaml to config.yaml..." -ForegroundColor Yellow
    Copy-Item $configExample $configActual
}

Write-Host "Starting uvicorn server at http://0.0.0.0:8000..." -ForegroundColor Green
uvicorn app.main:app --host 0.0.0.0 --port 8000 --reload

