# ======================================================================
# PaperFeed Server - Windows PowerShell 启动脚本
# ======================================================================
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$Host.UI.RawUI.WindowTitle = "PaperFeed Server"

$RootDir = Split-Path -Parent $PSScriptRoot
Set-Location $RootDir

$VenvActivate = Join-Path $RootDir "server\.venv\Scripts\Activate.ps1"
if (-not (Test-Path $VenvActivate)) {
    Write-Host "[错误] 未找到虚拟环境，请先运行 scripts\setup_windows.bat 或 scripts\setup_windows.ps1 进行初始化！" -ForegroundColor Red
    pause
    exit 1
}

& $VenvActivate

$env:PAPERFEED_CONFIG_PATH = Join-Path $RootDir "config\config.yaml"
Write-Host "======================================================================" -ForegroundColor Cyan
Write-Host " Starting PaperFeed Server..." -ForegroundColor Cyan
Write-Host " 配置文件路径: $env:PAPERFEED_CONFIG_PATH" -ForegroundColor Gray
Write-Host " Web 管理控制台: http://localhost:8000/admin" -ForegroundColor Green
Write-Host " API 接口文档:   http://localhost:8000/docs" -ForegroundColor Green
Write-Host " [提示] 局域网内 M5Stack 设备请配置本机的局域网 IP (例如 http://192.168.1.xxx:8000)" -ForegroundColor Yellow
Write-Host "======================================================================" -ForegroundColor Cyan
Write-Host "按 Ctrl+C 可停止服务。`n"

Set-Location (Join-Path $RootDir "server")
uvicorn app.main:app --host 0.0.0.0 --port 8000 --reload

