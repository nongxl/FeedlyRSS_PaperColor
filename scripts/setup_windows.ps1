# ======================================================================
# PaperFeed Server - Windows PowerShell 环境初始化脚本
# ======================================================================
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$Host.UI.RawUI.WindowTitle = "PaperFeed Server - 环境初始化"

Write-Host "======================================================================" -ForegroundColor Cyan
Write-Host "          PaperFeed Server - Windows 环境初始化脚本" -ForegroundColor Cyan
Write-Host "======================================================================" -ForegroundColor Cyan
Write-Host ""

$RootDir = Split-Path -Parent $PSScriptRoot
Set-Location $RootDir

# 1. 检查 Python 环境
try {
    $pythonVer = python --version 2>&1
    Write-Host "[成功] 检测到 Python: $pythonVer" -ForegroundColor Green
} catch {
    Write-Host "[错误] 未检测到 Python，请先安装 Python 3.10+ 并添加至系统 PATH。" -ForegroundColor Red
    pause
    exit 1
}

# 2. 创建 Python 虚拟环境
Write-Host "`n[1/4] 检查并创建 Python 虚拟环境..." -ForegroundColor Yellow
$VenvDir = Join-Path $RootDir "server\.venv"
if (-not (Test-Path $VenvDir)) {
    Write-Host "正在创建虚拟环境 $VenvDir ..."
    python -m venv $VenvDir
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[错误] 虚拟环境创建失败！" -ForegroundColor Red
        pause
        exit 1
    }
} else {
    Write-Host "虚拟环境 $VenvDir 已存在，跳过创建。" -ForegroundColor Green
}

# 3. 安装依赖
Write-Host "`n[2/4] 升级 pip 并安装依赖..." -ForegroundColor Yellow
$PipExe = Join-Path $VenvDir "Scripts\pip.exe"
$PythonExe = Join-Path $VenvDir "Scripts\python.exe"

& $PythonExe -m pip install --upgrade pip
& $PipExe install -e server
& $PipExe install pytest pytest-asyncio uvicorn[standard]

# 4. 检查目录与配置
Write-Host "`n[3/4] 检查数据与配置文件目录..." -ForegroundColor Yellow
$dirs = @("data\raw", "data\articles", "data\media", "data\manifests", "data\logs")
foreach ($d in $dirs) {
    $targetPath = Join-Path $RootDir $d
    if (-not (Test-Path $targetPath)) {
        New-Item -ItemType Directory -Path $targetPath -Force | Out-Null
    }
}

$ConfigYaml = Join-Path $RootDir "config\config.yaml"
$ConfigExample = Join-Path $RootDir "config\config.example.yaml"
if (-not (Test-Path $ConfigYaml)) {
    if (Test-Path $ConfigExample) {
        Copy-Item -Path $ConfigExample -Destination $ConfigYaml
        Write-Host "已从 config.example.yaml 复制生成 config.yaml" -ForegroundColor Green
    }
}

# 5. 运行自动化测试验证
Write-Host "`n[4/4] 运行服务端核心自动化测试套件..." -ForegroundColor Yellow
$PytestExe = Join-Path $VenvDir "Scripts\pytest.exe"
& $PytestExe server\tests -q

if ($LASTEXITCODE -eq 0) {
    Write-Host "`n======================================================================" -ForegroundColor Green
    Write-Host " [成功] 全量自动化测试通过！" -ForegroundColor Green
    Write-Host " 您现在可以通过运行 scripts\run_server.bat 或 scripts\run_server.ps1 启动服务。" -ForegroundColor Green
    Write-Host " 管理控制台访问地址: http://localhost:8000/admin" -ForegroundColor Green
    Write-Host "======================================================================`n" -ForegroundColor Green
} else {
    Write-Host "`n[警告] 部分自动化测试未通过，请检查上方日志。" -ForegroundColor Yellow
}

pause

