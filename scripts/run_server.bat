@echo off
chcp 65001 >nul
title PaperFeed Server
echo ======================================================================
echo           PaperFeed Server - 启动服务端
echo ======================================================================
echo.

cd /d "%~dp0.."

if not exist "server\.venv\Scripts\activate.bat" (
    echo [错误] 未找到虚拟环境，请先运行 scripts\setup_windows.bat 进行初始化！
    pause
    exit /b 1
)

call server\.venv\Scripts\activate.bat

set PAPERFEED_CONFIG_PATH=%cd%\config\config.yaml
echo [INFO] 配置文件路径: %PAPERFEED_CONFIG_PATH%
echo [INFO] 服务启动在: http://0.0.0.0:8000
echo [INFO] Web 管理控制台: http://localhost:8000/admin
echo [INFO] API 文档: http://localhost:8000/docs
echo [提示] 局域网内 M5Stack 设备请配置本机的局域网 IP (例如 http://192.168.1.xxx:8000)
echo.
echo 按 Ctrl+C 可停止服务。
echo.

cd server
uvicorn app.main:app --host 0.0.0.0 --port 8000 --reload
