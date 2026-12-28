#!/usr/bin/env bash
# ======================================================================
# PaperFeed Server - Linux / Raspberry Pi / NAS 环境初始化脚本
# ======================================================================
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(dirname "$SCRIPT_DIR")"
cd "$ROOT_DIR"

echo "======================================================================"
echo "          PaperFeed Server - Linux 环境初始化"
echo "======================================================================"

# 检查 Python 3
if ! command -v python3 &> /dev/null; then
    echo "[错误] 未检测到 python3，请先安装 Python 3.10 及以上版本。"
    exit 1
fi

echo "[1/4] 创建 Python 虚拟环境..."
if [ ! -d "server/.venv" ]; then
    python3 -m venv server/.venv
    echo "虚拟环境 server/.venv 创建完成。"
else
    echo "虚拟环境 server/.venv 已存在，跳过创建。"
fi

echo "[2/4] 安装依赖..."
source server/.venv/bin/activate
pip install --upgrade pip
pip install -e server
pip install pytest pytest-asyncio uvicorn[standard]

echo "[3/4] 检查数据与配置文件目录..."
mkdir -p data/raw data/articles data/media data/manifests data/logs
if [ ! -f "config/config.yaml" ] && [ -f "config/config.example.yaml" ]; then
    cp config/config.example.yaml config/config.yaml
    echo "已从 config.example.yaml 复制生成 config.yaml"
fi

echo "[4/4] 运行服务端自动化测试套件..."
pytest server/tests -q

echo "======================================================================"
echo " 初始化完成！"
echo " 启动服务命令: ./scripts/run_server.sh"
echo " 管理控制台: http://localhost:8000/admin"
echo "======================================================================"

