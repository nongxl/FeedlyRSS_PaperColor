#!/usr/bin/env bash
# ======================================================================
# PaperFeed Server - Linux 启动服务
# ======================================================================
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(dirname "$SCRIPT_DIR")"
cd "$ROOT_DIR"

if [ ! -f "server/.venv/bin/activate" ]; then
    echo "[错误] 虚拟环境未初始化，请先运行 ./scripts/setup_linux.sh"
    exit 1
fi

source server/.venv/bin/activate
export PAPERFEED_CONFIG_PATH="${PAPERFEED_CONFIG_PATH:-$ROOT_DIR/config/config.yaml}"

echo "======================================================================"
echo " Starting PaperFeed Server..."
echo " Config: $PAPERFEED_CONFIG_PATH"
echo " Web Admin: http://0.0.0.0:8000/admin"
echo " Docs: http://0.0.0.0:8000/docs"
echo "======================================================================"

cd server
exec uvicorn app.main:app --host 0.0.0.0 --port 8000 --reload

