# ======================================================================
# PaperFeed Device - M5Stack PaperColor 固件编译与烧录 PowerShell 脚本
# ======================================================================
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$Host.UI.RawUI.WindowTitle = "PaperFeed Device - 固件烧录"

Write-Host "======================================================================" -ForegroundColor Cyan
Write-Host "     PaperFeed Device - M5Stack PaperColor 固件编译与烧录" -ForegroundColor Cyan
Write-Host "======================================================================" -ForegroundColor Cyan
Write-Host ""

$RootDir = Split-Path -Parent $PSScriptRoot
Set-Location $RootDir

# 检查 pio 是否可用
$pioCmd = Get-Command pio -ErrorAction SilentlyContinue
if (-not $pioCmd) {
    $pioFallback = "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe"
    if (Test-Path $pioFallback) {
        $env:PATH = "$env:USERPROFILE\.platformio\penv\Scripts;$env:PATH"
    } else {
        Write-Host "[错误] 未检测到 PlatformIO CLI (pio)。" -ForegroundColor Red
        Write-Host "请确保已在 VSCode 安装 PlatformIO 插件，或在终端运行: pip install platformio" -ForegroundColor Yellow
        pause
        exit 1
    }
}

Write-Host "[1/3] 正在检测已连接的串口设备..." -ForegroundColor Yellow
pio device list

Write-Host "`n[2/3] 开始编译并烧录固件至 M5Stack PaperColor..." -ForegroundColor Yellow
Write-Host "(请确保 USB-C 数据线已连接设备，且处于开机或下载模式)`n" -ForegroundColor Gray

pio run -e m5stack-papercolor -t upload
if ($LASTEXITCODE -ne 0) {
    Write-Host "`n======================================================================" -ForegroundColor Red
    Write-Host " [烧录失败] 常见原因及解决方法:" -ForegroundColor Red
    Write-Host " 1. 串口被占用: 请关闭正在运行的串口监视器或串口助手软件。" -ForegroundColor Yellow
    Write-Host " 2. 权限/接触问题: 重新插拔 USB-C 数据线或更换 USB 端口。" -ForegroundColor Yellow
    Write-Host " 3. 手动进入下载模式: 长按按键或重新上电后再次尝试。" -ForegroundColor Yellow
    Write-Host "======================================================================" -ForegroundColor Red
    pause
    exit 1
}

Write-Host "`n======================================================================" -ForegroundColor Green
Write-Host " [烧录成功] M5Stack PaperColor 固件已成功上传！" -ForegroundColor Green
Write-Host "======================================================================`n" -ForegroundColor Green

$openMonitor = Read-Host "是否立即启动串口监视器查看设备日志? (Y/N, 默认 Y)"
if ([string]::IsNullOrWhiteSpace($openMonitor) -or $openMonitor.Trim().ToUpper() -eq "Y") {
    Write-Host "正在启动串口监视器 (波特率 115200，按 Ctrl+C 退出)..." -ForegroundColor Cyan
    pio device monitor -b 115200
}

pause

