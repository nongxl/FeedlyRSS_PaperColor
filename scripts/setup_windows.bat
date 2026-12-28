@echo off
chcp 65001 >nul
title PaperFeed Server - 环境初始化
echo ======================================================================
echo           PaperFeed Server - Windows 环境初始化脚本
echo ======================================================================
echo.

cd /d "%~dp0.."

REM 检查 Python
python --version >nul 2>&1
if errorlevel 1 (
    echo [错误] 未检测到 Python，请先安装 Python 3.10 及以上版本并将其添加至系统 PATH。
    pause
    exit /b 1
)

echo [1/4] 检查并创建 Python 虚拟环境...
if not exist "server\.venv" (
    echo 正在创建虚拟环境 server\.venv ...
    python -m venv server\.venv
    if errorlevel 1 (
        echo [错误] 虚拟环境创建失败！
        pause
        exit /b 1
    )
) else (
    echo 虚拟环境 server\.venv 已存在，跳过创建。
)

echo.
echo [2/4] 升级 pip 并安装依赖...
call server\.venv\Scripts\activate.bat
python -m pip install --upgrade pip
pip install -e server
pip install pytest pytest-asyncio uvicorn[standard]
if errorlevel 1 (
    echo [警告] 部分依赖安装可能有提示，请检查网络或输出日志。
)

echo.
echo [3/4] 检查数据与配置文件目录...
if not exist "data\raw" mkdir data\raw
if not exist "data\articles" mkdir data\articles
if not exist "data\media" mkdir data\media
if not exist "data\manifests" mkdir data\manifests
if not exist "data\logs" mkdir data\logs

if not exist "config\config.yaml" (
    if exist "config\config.example.yaml" (
        echo 正在复制 config\config.example.yaml 到 config\config.yaml ...
        copy config\config.example.yaml config\config.yaml >nul
    ) else (
        echo [提示] 未找到 config.example.yaml，请手动确认 config/config.yaml。
    )
)

echo.
echo [4/4] 运行服务端核心自动化测试套件...
pytest server\tests -q
if errorlevel 1 (
    echo [警告] 自动化测试有未通过项，请检查上方日志。
) else (
    echo [成功] 全量 38 项自动化测试全部通过！
)

echo.
echo ======================================================================
echo  初始化完成！您现在可以通过运行 scripts\run_server.bat 启动服务。
echo  管理控制台访问地址: http://localhost:8000/admin
echo ======================================================================
echo.
pause
