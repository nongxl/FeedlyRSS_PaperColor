@echo off
chcp 65001 >nul
title PaperFeed Device - 固件烧录
echo ======================================================================
echo           PaperFeed Device - M5Stack PaperColor 固件编译与烧录
echo ======================================================================
echo.

cd /d "%~dp0.."

REM 检查 PlatformIO 命令
where pio >nul 2>&1
if errorlevel 1 (
    if exist "%USERPROFILE%\.platformio\penv\Scripts\pio.exe" (
        set "PATH=%USERPROFILE%\.platformio\penv\Scripts;%PATH%"
    ) else (
        echo [错误] 未检测到 PlatformIO CLI (pio)。
        echo 请确保已在 VSCode 安装 PlatformIO 插件，或运行: pip install platformio
        pause
        exit /b 1
    )
)

echo [1/3] 正在检测已连接的串口设备...
pio device list
echo.

echo [2/3] 开始编译并烧录固件至 M5Stack PaperColor...
echo (请确保 USB-C 数据线已连接设备，且处于开机或下载模式)
echo.

pio run -e m5stack-papercolor -t upload
if errorlevel 1 (
    echo.
    echo ======================================================================
    echo [烧录失败] 常见原因及解决方法:
    echo 1. 串口被占用: 请关闭已打开的串口监视器或串口助手软件。
    echo 2. 权限问题: 重新插拔 USB 数据线或更换 USB 端口。
    echo 3. 手动进入下载模式: 长按按键或重新上电后再次尝试。
    echo ======================================================================
    pause
    exit /b 1
)

echo.
echo ======================================================================
echo [烧录成功] M5Stack PaperColor 固件已成功上传！
echo ======================================================================
echo.
set /p open_monitor="是否立即启动串口监视器查看设备日志? (Y/N, 默认 Y): "
if /i "%open_monitor%"=="" set open_monitor=Y
if /i "%open_monitor%"=="Y" (
    echo 正在启动串口监视器 (波特率 115200，按 Ctrl+C 退出)...
    pio device monitor -b 115200
)

pause
