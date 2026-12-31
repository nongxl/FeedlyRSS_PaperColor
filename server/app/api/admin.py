"""PaperFeed Embedded Administrative Web Interface."""

from __future__ import annotations

import html as html_lib
import json
import os
from datetime import datetime, timezone
from typing import Optional
from fastapi import APIRouter, Depends, File, Form, HTTPException, Request, UploadFile
from fastapi.responses import HTMLResponse, RedirectResponse
from sqlalchemy import func, select
from sqlalchemy.ext.asyncio import AsyncSession

from app.models.entities import Article, Device, Feed, ReadingQueue
from app.adapters.opml import parse_opml
from app.core.config import save_concurrency_settings, save_reading_queue_settings
from app.services.feed_service import FeedService

router = APIRouter(tags=["Admin Interface"])


def _format_local_time_html(dt: Optional[datetime], fallback: str) -> str:
    """Format a UTC/naive datetime into server local time with a browser-local fallback."""
    if dt is None:
        return fallback
    utc_dt = dt.replace(tzinfo=timezone.utc) if dt.tzinfo is None else dt.astimezone(timezone.utc)
    local_str = utc_dt.astimezone().strftime("%Y-%m-%d %H:%M")
    iso_z = utc_dt.strftime("%Y-%m-%dT%H:%M:%SZ")
    return f'<span class="local-time" data-utc="{iso_z}">{local_str}</span>'


async def get_session(request: Request):
    db_manager = request.app.state.db_manager
    async with db_manager.session_factory() as session:
        yield session


ADMIN_HTML_TEMPLATE = """<!DOCTYPE html>
<html lang="zh-CN">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>PaperFeed 管理控制台</title>
  <style>
    :root {
      --bg: #f5f6f8;
      --card-bg: #ffffff;
      --text: #222222;
      --text-muted: #666666;
      --primary: #1a73e8;
      --primary-hover: #1557b0;
      --accent-red: #d93025;
      --accent-green: #188038;
      --accent-yellow: #f29900;
      --border: #e0e0e0;
      --font-mono: SFMono-Regular, Consolas, "Liberation Mono", Menlo, Courier, monospace;
    }
    * { box-sizing: border-box; margin: 0; padding: 0; }
    body {
      font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
      background: var(--bg);
      color: var(--text);
      line-height: 1.5;
      padding-bottom: 60px;
    }
    header {
      background: #111;
      color: #fff;
      padding: 16px 24px;
      display: flex;
      justify-content: space-between;
      align-items: center;
      box-shadow: 0 2px 4px rgba(0,0,0,0.1);
    }
    header h1 { font-size: 20px; font-weight: 600; letter-spacing: 0.5px; }
    header .badge {
      background: var(--accent-red);
      color: #fff;
      padding: 3px 8px;
      border-radius: 4px;
      font-size: 12px;
      font-weight: 500;
      margin-left: 8px;
    }
    .container { max-width: 1200px; margin: 24px auto; padding: 0 16px; }
    .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(280px, 1fr)); gap: 16px; margin-bottom: 24px; }
    .card {
      background: var(--card-bg);
      border: 1px solid var(--border);
      border-radius: 8px;
      padding: 20px;
      box-shadow: 0 1px 3px rgba(0,0,0,0.03);
    }
    .card h2 {
      font-size: 16px;
      margin-bottom: 12px;
      display: flex;
      justify-content: space-between;
      align-items: center;
      color: #111;
      border-bottom: 1px solid var(--border);
      padding-bottom: 8px;
    }
    .stat-number { font-size: 28px; font-weight: 700; color: var(--primary); }
    .stat-label { font-size: 13px; color: var(--text-muted); }
    table { width: 100%; border-collapse: collapse; margin-top: 10px; font-size: 13px; }
    th, td { text-align: left; padding: 10px; border-bottom: 1px solid var(--border); }
    th { background: #fafafa; font-weight: 600; color: #444; }
    .btn {
      display: inline-block;
      background: var(--primary);
      color: white;
      border: none;
      padding: 7px 14px;
      border-radius: 4px;
      cursor: pointer;
      font-size: 13px;
      font-weight: 500;
      text-decoration: none;
      transition: background 0.15s ease;
    }
    .btn:hover { background: var(--primary-hover); }
    .btn-red { background: var(--accent-red); }
    .btn-red:hover { background: #b31d13; }
    .btn-green { background: var(--accent-green); }
    .btn-green:hover { background: #13652c; }
    .tag {
      display: inline-block;
      padding: 2px 6px;
      border-radius: 3px;
      font-size: 11px;
      font-weight: 600;
    }
    .tag-green { background: #e6f4ea; color: var(--accent-green); }
    .tag-blue { background: #e8f0fe; color: var(--primary); }
    .tag-red { background: #fce8e6; color: var(--accent-red); }
    .tag-yellow { background: #fef7e0; color: var(--accent-yellow); }
    .form-group { margin-bottom: 12px; }
    .form-group label { display: block; font-size: 13px; font-weight: 500; margin-bottom: 4px; }
    .form-group input, .form-group select {
      width: 100%;
      padding: 8px;
      border: 1px solid var(--border);
      border-radius: 4px;
      font-size: 13px;
    }
    .code-box {
      background: #272822;
      color: #f8f8f2;
      font-family: var(--font-mono);
      padding: 12px;
      border-radius: 6px;
      font-size: 12px;
      overflow-x: auto;
      margin-top: 8px;
    }
    .article-link {
      color: #111;
      text-decoration: none;
      font-weight: 500;
      cursor: pointer;
    }
    .article-link:hover { color: var(--primary); text-decoration: underline; }
    .modal-backdrop {
      display: none;
      position: fixed;
      inset: 0;
      background: rgba(0, 0, 0, 0.55);
      z-index: 1000;
      justify-content: center;
      align-items: center;
      padding: 24px;
    }
    .modal-backdrop.open { display: flex; }
    .reader-modal {
      background: #fff;
      width: 100%;
      max-width: 780px;
      max-height: 88vh;
      border-radius: 10px;
      box-shadow: 0 12px 40px rgba(0,0,0,0.22);
      display: flex;
      flex-direction: column;
      overflow: hidden;
    }
    .reader-header {
      padding: 18px 24px;
      border-bottom: 1px solid var(--border);
      display: flex;
      justify-content: space-between;
      align-items: flex-start;
      gap: 16px;
      background: #fafafa;
    }
    .reader-title { font-size: 20px; font-weight: 700; color: #111; line-height: 1.35; }
    .reader-meta { font-size: 12px; color: var(--text-muted); margin-top: 6px; display: flex; flex-wrap: wrap; gap: 12px; }
    .reader-body {
      padding: 22px 26px;
      overflow-y: auto;
      line-height: 1.75;
      font-size: 15px;
      color: #222;
    }
    .reader-body p { margin-bottom: 14px; }
    .reader-body h1, .reader-body h2, .reader-body h3, .reader-body h4 { margin: 18px 0 10px; color: #111; }
    .reader-body blockquote {
      margin: 14px 0;
      padding: 10px 14px;
      border-left: 4px solid var(--primary);
      background: #f5f8fc;
      color: #444;
    }
    .reader-body pre {
      background: #272822;
      color: #f8f8f2;
      padding: 12px;
      border-radius: 6px;
      overflow-x: auto;
      margin: 14px 0;
      font-family: var(--font-mono);
      font-size: 13px;
    }
    .reader-body img { max-width: 100%; height: auto; border-radius: 6px; margin: 10px 0; display: block; }
    .reader-body ul, .reader-body ol { margin: 10px 0 14px 22px; }
    .reader-body hr { border: none; border-top: 1px solid var(--border); margin: 18px 0; }
  </style>
</head>
<body>
  <header>
    <div>
      <span>PaperFeed Server</span>
      <span class="badge">v1.0.0</span>
    </div>
    <div>
      <button class="btn btn-green" onclick="triggerSyncNow()">立即全量更新 (Sync Now)</button>
    </div>
  </header>

  <div class="container">
    <!-- Top Stats -->
    <div class="grid">
      <div class="card">
        <div class="stat-label">订阅源总数</div>
        <div class="stat-number">__FEED_COUNT__</div>
        <div class="stat-label" style="margin-top:4px;">活动源: __ACTIVE_FEED_COUNT__ 个</div>
      </div>
      <div class="card">
        <div class="stat-label">待读杂志总预算</div>
        <div class="stat-number">__QUEUE_MINUTES__ <span style="font-size:14px;font-weight:normal;">分钟</span></div>
        <div class="stat-label" style="margin-top:4px;">待读文章: __QUEUE_COUNT__ 篇</div>
      </div>
      <div class="card">
        <div class="stat-label">已配对设备</div>
        <div class="stat-number">__DEVICE_COUNT__</div>
        <div class="stat-label" style="margin-top:4px;">配对码: <strong style="color:var(--accent-red);">__PAIRING_CODE__</strong></div>
      </div>
    </div>

    <!-- Feeds & OPML -->
    <div class="card" style="margin-bottom: 24px;">
      <h2>
        <span>订阅源管理 (Feeds)</span>
        <div style="display:flex; gap:8px; flex-wrap:wrap;">
          <button class="btn" onclick="toggleAddFeed()">+ 添加订阅源</button>
          <button class="btn btn-green" onclick="refreshAllFeeds(this)">全部刷新</button>
          <button class="btn" style="background:#e67e22;" onclick="runStorageCleanup(this)">清理过期数据</button>
          <a href="/api/v1/feeds/export/opml" class="btn" style="background:#5f6368;">导出 OPML</a>
        </div>
      </h2>

      <!-- Add Feed Form (hidden by default) -->
      <div id="addFeedForm" style="display:none; margin-bottom: 16px; background:#f9f9f9; padding: 16px; border-radius:6px; border:1px solid var(--border);">
        <form method="POST" action="/admin/feeds/add">
          <div class="form-group">
            <label>RSS / Atom 订阅链接 URL</label>
            <input type="url" name="url" placeholder="https://example.com/feed.xml" required>
          </div>
          <div class="form-group">
            <label>源名称 (可选，留空自动使用链接)</label>
            <input type="text" name="title" placeholder="如：科技快讯">
          </div>
          <div style="display:grid; grid-template-columns: 1fr 1fr; gap:12px;">
            <div class="form-group">
              <label>分类 (可选)</label>
              <input type="text" name="category" placeholder="如：Tech, News">
            </div>
            <div class="form-group">
              <label>代理策略</label>
              <select name="proxy_policy">
                <option value="default">跟随全局默认</option>
                <option value="direct">直连 (不使用代理)</option>
                <option value="custom">自定义代理</option>
              </select>
            </div>
          </div>
          <div class="form-group">
            <label>自定义代理 URL (仅策略为“自定义代理”时生效)</label>
            <input type="text" name="custom_proxy_url" placeholder="http://127.0.0.1:7890">
          </div>
          <button type="submit" class="btn">提交添加</button>
          <button type="button" class="btn" style="background:#888;" onclick="toggleAddFeed()">取消</button>
        </form>
      </div>

      <!-- Feed Table -->
      <table>
        <thead>
          <tr>
            <th>ID</th>
            <th>源标题</th>
            <th>URL</th>
            <th>分类</th>
            <th>缓存文章数</th>
            <th>抓取状态</th>
            <th>最后抓取时间</th>
            <th>操作</th>
          </tr>
        </thead>
        <tbody>
          __FEED_ROWS__
        </tbody>
      </table>

      <!-- OPML Import -->
      <div style="margin-top: 20px; padding-top: 16px; border-top: 1px dashed var(--border);">
        <h3 style="font-size:14px; margin-bottom: 8px;">导入 OPML 订阅文件</h3>
        <form method="POST" action="/admin/opml/upload" enctype="multipart/form-data" style="display:flex; gap:10px; align-items:center;">
          <input type="file" name="file" accept=".opml,.xml" required style="font-size:13px;">
          <button type="submit" class="btn btn-green">导入 OPML</button>
        </form>
      </div>
    </div>

    <!-- Queue & Scheduling Settings -->
    <div class="card" style="margin-bottom: 24px;">
      <h2><span>阅读队列与编排配置 (Queue Settings)</span></h2>
      <form method="POST" action="/admin/settings/reading-queue">
        <div style="display:grid; grid-template-columns: repeat(auto-fit, minmax(210px, 1fr)); gap:14px;">
          <div class="form-group">
            <label>每个订阅源最多入队文章数</label>
            <input type="number" name="max_articles_per_feed" min="1" max="50" value="__MAX_ARTICLES_PER_FEED__" required>
          </div>
          <div class="form-group">
            <label>目标总阅读时长预算 (分钟)</label>
            <input type="number" name="target_inventory_minutes" min="15" max="1440" value="__TARGET_INVENTORY_MINUTES__" required>
          </div>
          <div class="form-group">
            <label>新鲜文章时间窗口 (小时)</label>
            <input type="number" name="fresh_window_hours" min="1" max="720" value="__FRESH_WINDOW_HOURS__" required>
          </div>
          <div class="form-group">
            <label>近期文章占比 (0.1 ~ 1.0)</label>
            <input type="number" name="fresh_ratio" min="0.1" max="1.0" step="0.05" value="__FRESH_RATIO__" required>
          </div>
        </div>
        <div style="display:flex; gap:10px; align-items:center; margin-top:4px; flex-wrap:wrap;">
          <button type="submit" name="rebalance" value="0" class="btn">保存配置</button>
          <button type="submit" name="rebalance" value="1" class="btn btn-green">保存并立即重排队列</button>
          <span style="font-size:12px; color:var(--text-muted);">修改后自动写入 config.yaml 并立即生效，无需重启服务。</span>
        </div>
      </form>
    </div>

    <!-- Concurrency Settings -->
    <div class="card" style="margin-bottom: 24px;">
      <h2><span>并发与批处理配置 (Concurrency Settings)</span></h2>
      <form method="POST" action="/admin/settings/concurrency">
        <div style="display:grid; grid-template-columns: repeat(auto-fit, minmax(210px, 1fr)); gap:14px;">
          <div class="form-group">
            <label>订阅源并发抓取数 (1 ~ 32)</label>
            <input type="number" name="max_concurrent_fetches" min="1" max="32" value="__MAX_CONCURRENT_FETCHES__" required>
          </div>
          <div class="form-group">
            <label>文章并发提取数 (1 ~ 20)</label>
            <input type="number" name="max_concurrent_articles" min="1" max="20" value="__MAX_CONCURRENT_ARTICLES__" required>
          </div>
          <div class="form-group">
            <label>单篇图片并发下载数 (1 ~ 20)</label>
            <input type="number" name="max_concurrent_downloads" min="1" max="20" value="__MAX_CONCURRENT_DOWNLOADS__" required>
          </div>
        </div>
        <div style="display:flex; gap:10px; align-items:center; margin-top:4px; flex-wrap:wrap;">
          <button type="submit" class="btn">保存并发配置</button>
          <span style="font-size:12px; color:var(--text-muted);">修改后自动写入 config.yaml 并立即生效，无需重启服务。</span>
        </div>
      </form>
    </div>

    <!-- Active Queue Preview -->
    <div class="card" style="margin-bottom: 24px;">
      <h2><span>当前期刊阅读队列 (Magazine Queue)</span></h2>
      <table>
        <thead>
          <tr>
            <th>优先级</th>
            <th>文章标题</th>
            <th>来源 Feed</th>
            <th>发布时间</th>
            <th>预估阅读时间</th>
            <th>池分类</th>
            <th>操作</th>
          </tr>
        </thead>
        <tbody>
          __QUEUE_ROWS__
        </tbody>
      </table>
    </div>

    <!-- Devices & Pairing -->
    <div class="card">
      <h2><span>设备与配对管理 (Devices)</span></h2>
      <table>
        <thead>
          <tr>
            <th>ID</th>
            <th>设备 UID</th>
            <th>设备名称</th>
            <th>状态</th>
            <th>最后连接时间</th>
            <th>操作</th>
          </tr>
        </thead>
        <tbody>
          __DEVICE_ROWS__
        </tbody>
      </table>

      <div style="margin-top: 16px; font-size:13px; color:var(--text-muted);">
        <p>💡 <strong>设备首次配对指引</strong>：在 M5Stack PaperColor 的 <code>/sdcard/paperfeed/config/config.json</code> 中填写本服务器的局域网 IP（如 <code>http://192.168.x.x:8000</code>），配对码为 <code>__PAIRING_CODE__</code>。设备开机按下 BtnA 即可一键自动配对并下载数字杂志。</p>
      </div>
    </div>
  </div>

  <!-- Feed Error Detail Modal -->
  <div id="feedErrorModal" class="modal-backdrop" onclick="if (event.target === this) closeFeedErrorModal()">
    <div class="reader-modal" style="max-width: 600px;">
      <div class="reader-header">
        <div>
          <div id="errModalTitle" class="reader-title" style="font-size:17px;">抓取失败详情</div>
          <div id="errModalMeta" class="reader-meta"></div>
        </div>
        <button class="btn btn-red" onclick="closeFeedErrorModal()">关闭</button>
      </div>
      <div class="reader-body" style="padding:20px 24px;">
        <p style="font-size:13px;color:var(--text-muted);margin-bottom:10px;">说明：状态标签括号中的数字表示该订阅源<strong>连续抓取失败的次数</strong>（一旦某次抓取成功会自动清零）。</p>
        <div style="font-size:13px;font-weight:600;margin-bottom:6px;">最近一次错误信息：</div>
        <pre id="errModalDetail" style="white-space:pre-wrap;word-break:break-all;margin:0;"></pre>
      </div>
    </div>
  </div>

  <!-- Edit Feed Modal -->
  <div id="editFeedModal" class="modal-backdrop" onclick="if (event.target === this) closeEditFeedModal()">
    <div class="reader-modal" style="max-width: 520px;">
      <div class="reader-header">
        <div class="reader-title" style="font-size:17px;">编辑订阅源</div>
        <button class="btn btn-red" onclick="closeEditFeedModal()">关闭</button>
      </div>
      <div class="reader-body" style="padding:20px 24px;">
        <form id="editFeedForm" onsubmit="submitEditFeed(event)">
          <input type="hidden" id="editFeedId">
          <div class="form-group">
            <label>订阅源 URL (只读)</label>
            <input type="text" id="editFeedUrl" readonly style="background:#f5f5f5; color:#666;">
          </div>
          <div class="form-group">
            <label>源名称</label>
            <input type="text" id="editFeedTitle" required>
          </div>
          <div class="form-group">
            <label>分类</label>
            <input type="text" id="editFeedCategory" placeholder="如：Tech, News">
          </div>
          <div class="form-group">
            <label>代理策略</label>
            <select id="editFeedProxyPolicy">
              <option value="default">跟随全局默认</option>
              <option value="direct">直连 (不使用代理)</option>
              <option value="custom">自定义代理</option>
            </select>
          </div>
          <div class="form-group">
            <label>自定义代理 URL</label>
            <input type="text" id="editFeedCustomProxy" placeholder="http://127.0.0.1:7890">
          </div>
          <div class="form-group" style="display:flex; align-items:center; gap:8px;">
            <input type="checkbox" id="editFeedActive" style="width:auto;">
            <label for="editFeedActive" style="margin:0;">启用该订阅源</label>
          </div>
          <div style="display:flex; gap:8px; justify-content:flex-end; margin-top:16px;">
            <button type="button" class="btn" style="background:#888;" onclick="closeEditFeedModal()">取消</button>
            <button type="submit" class="btn">保存修改</button>
          </div>
        </form>
      </div>
    </div>
  </div>

  <!-- Article Reader Modal -->
  <div id="readerModal" class="modal-backdrop" onclick="if (event.target === this) closeArticleReader()">
    <div class="reader-modal">
      <div class="reader-header">
        <div>
          <div id="readerTitle" class="reader-title">加载中...</div>
          <div id="readerMeta" class="reader-meta"></div>
        </div>
        <div style="display:flex; gap:8px; flex-shrink:0;">
          <button type="button" id="readerImgModeBtn" class="btn" style="background:#188038;" onclick="toggleReaderImgMode()" title="在原图与墨水屏6色抖动预览间切换">原图模式</button>
          <a id="readerSourceLink" href="#" target="_blank" rel="noopener" class="btn" style="background:#5f6368; display:none;">原文</a>
          <button class="btn btn-red" onclick="closeArticleReader()">关闭</button>
        </div>
      </div>
      <div id="readerBody" class="reader-body"></div>
    </div>
  </div>

  <script>
    function formatLocalTimeStr(isoStr) {
      if (!isoStr) return '';
      var s = String(isoStr).trim();
      if (!/[zZ]$|[+-]\\d{2}:?\\d{2}$/.test(s)) s += 'Z';
      var d = new Date(s);
      if (isNaN(d.getTime())) return isoStr;
      var pad = function(n) { return n < 10 ? '0' + n : '' + n; };
      return d.getFullYear() + '-' + pad(d.getMonth() + 1) + '-' + pad(d.getDate()) +
             ' ' + pad(d.getHours()) + ':' + pad(d.getMinutes());
    }

    document.addEventListener('DOMContentLoaded', function() {
      document.querySelectorAll('.local-time[data-utc]').forEach(function(el) {
        var utc = el.getAttribute('data-utc');
        if (utc) el.textContent = formatLocalTimeStr(utc);
      });
    });

    document.addEventListener('keydown', function(e) {
      if (e.key === 'Escape') {
        closeArticleReader();
        closeEditFeedModal();
        closeFeedErrorModal();
      }
    });

    function openFeedErrorModal(btn) {
      var data = JSON.parse(btn.getAttribute('data-error'));
      document.getElementById('errModalTitle').textContent = (data.title || '订阅源') + ' · 抓取失败详情';
      document.getElementById('errModalMeta').textContent =
        '连续失败次数: ' + (data.failure_count || 0) + ' 次 · 代理策略: ' + (data.proxy_policy || 'default') +
        (data.url ? ' · ' + data.url : '');
      document.getElementById('errModalDetail').textContent =
        data.last_error || '暂无详细错误日志，请点击该行的“刷新”按钮重新抓取以获取最新错误。';
      document.getElementById('feedErrorModal').classList.add('open');
    }

    function closeFeedErrorModal() {
      document.getElementById('feedErrorModal').classList.remove('open');
    }

    function openEditFeedModal(btn) {
      var data = JSON.parse(btn.getAttribute('data-feed'));
      document.getElementById('editFeedId').value = data.id;
      document.getElementById('editFeedUrl').value = data.url || '';
      document.getElementById('editFeedTitle').value = data.title || '';
      document.getElementById('editFeedCategory').value = data.category || '';
      document.getElementById('editFeedProxyPolicy').value = data.proxy_policy || 'default';
      document.getElementById('editFeedCustomProxy').value = data.custom_proxy_url || '';
      document.getElementById('editFeedActive').checked = !!data.is_active;
      document.getElementById('editFeedModal').classList.add('open');
    }

    function closeEditFeedModal() {
      document.getElementById('editFeedModal').classList.remove('open');
    }

    async function submitEditFeed(e) {
      e.preventDefault();
      var feedId = document.getElementById('editFeedId').value;
      var payload = {
        title: document.getElementById('editFeedTitle').value.trim(),
        category: document.getElementById('editFeedCategory').value.trim() || null,
        proxy_policy: document.getElementById('editFeedProxyPolicy').value,
        custom_proxy_url: document.getElementById('editFeedCustomProxy').value.trim() || null,
        is_active: document.getElementById('editFeedActive').checked
      };
      try {
        const res = await fetch('/api/v1/feeds/' + feedId, {
          method: 'PUT',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify(payload)
        });
        if (!res.ok) throw new Error('HTTP ' + res.status);
        window.location.reload();
      } catch (err) {
        alert('保存失败: ' + err);
      }
    }

    async function toggleFeedActive(feedId, nextActive) {
      try {
        const res = await fetch('/api/v1/feeds/' + feedId, {
          method: 'PUT',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ is_active: nextActive })
        });
        if (!res.ok) throw new Error('HTTP ' + res.status);
        window.location.reload();
      } catch (err) {
        alert('操作失败: ' + err);
      }
    }

    async function deleteFeed(feedId, feedTitle) {
      if (!confirm('确定删除订阅源「' + feedTitle + '」及其所有关联文章？此操作不可恢复。')) return;
      try {
        const res = await fetch('/api/v1/feeds/' + feedId, { method: 'DELETE' });
        if (!res.ok) throw new Error('HTTP ' + res.status);
        window.location.reload();
      } catch (err) {
        alert('删除失败: ' + err);
      }
    }

    async function refreshAllFeeds(btn) {
      if (btn) { btn.disabled = true; btn.textContent = '刷新中...'; }
      try {
        const res = await fetch('/api/v1/feeds/refresh-all', { method: 'POST' });
        const data = await res.json();
        alert('全部订阅源刷新完成：' + JSON.stringify(data));
        window.location.reload();
      } catch (err) {
        alert('刷新失败: ' + err);
        if (btn) { btn.disabled = false; btn.textContent = '全部刷新'; }
      }
    }

    async function runStorageCleanup(btn) {
      if (btn) { btn.disabled = true; btn.textContent = '清理中...'; }
      try {
        const res = await fetch('/admin/storage/cleanup', { method: 'POST' });
        const data = await res.json();
        const kb = ((data.reclaimed_bytes || 0) / 1024).toFixed(1);
        alert(
          `清理完成：归档文章 ${data.articles_purged} 篇，删除 JSON ${data.json_files_deleted} 个，删除图片 ${data.media_files_deleted} 张，释放 ${kb} KB`
        );
        window.location.reload();
      } catch (err) {
        alert('清理失败: ' + err);
      } finally {
        if (btn) { btn.disabled = false; btn.textContent = '清理过期数据'; }
      }
    }

    function escapeHtml(str) {
      return String(str || '')
        .replace(/&/g, '&amp;')
        .replace(/</g, '&lt;')
        .replace(/>/g, '&gt;')
        .replace(/"/g, '&quot;');
    }

    var _readerShowOriginal = true;
    function handleReaderImgError(img) {
      var fallback = img.getAttribute('data-dither-src');
      if (fallback && img.getAttribute('src') !== fallback) {
        img.setAttribute('src', fallback);
      }
    }

    function toggleReaderImgMode() {
      _readerShowOriginal = !_readerShowOriginal;
      var btn = document.getElementById('readerImgModeBtn');
      if (btn) {
        btn.textContent = _readerShowOriginal ? '原图模式' : '墨水屏模式';
        btn.style.background = _readerShowOriginal ? '#188038' : '#1a73e8';
      }
      var imgs = document.querySelectorAll('#readerBody img[data-dither-src]');
      imgs.forEach(function(img) {
        var nextSrc = _readerShowOriginal ? img.getAttribute('data-orig-src') : img.getAttribute('data-dither-src');
        if (nextSrc && img.getAttribute('src') !== nextSrc) {
          img.setAttribute('src', nextSrc);
        }
      });
    }

    function closeArticleReader() {
      document.getElementById('readerModal').classList.remove('open');
    }

    async function openArticleReader(articleId) {
      var modal = document.getElementById('readerModal');
      var titleEl = document.getElementById('readerTitle');
      var metaEl = document.getElementById('readerMeta');
      var bodyEl = document.getElementById('readerBody');
      var linkEl = document.getElementById('readerSourceLink');

      titleEl.textContent = '正在加载文章...';
      metaEl.textContent = '';
      bodyEl.innerHTML = '<p style="color:#666;">加载中，请稍候...</p>';
      linkEl.style.display = 'none';
      modal.classList.add('open');

      try {
        const res = await fetch('/api/v1/articles/' + articleId);
        if (!res.ok) throw new Error('HTTP ' + res.status);
        const art = await res.json();

        titleEl.textContent = art.title || '无标题';
        var metaParts = [];
        if (art.feed_title) metaParts.push('来源: ' + art.feed_title);
        if (art.author) metaParts.push('作者: ' + art.author);
        if (art.published_at) metaParts.push('发布: ' + formatLocalTimeStr(art.published_at));
        if (art.estimated_reading_minutes) metaParts.push('约 ' + art.estimated_reading_minutes + ' 分钟');
        metaEl.textContent = metaParts.join(' · ');

        if (art.url) {
          linkEl.href = art.url;
          linkEl.style.display = 'inline-block';
        }

        var blocks = art.content_blocks || [];
        if (blocks.length > 0) {
          bodyEl.innerHTML = blocks.map(function(b) {
            if (b.type === 'paragraph') return '<p>' + escapeHtml(b.text) + '</p>';
            if (b.type === 'heading') {
              var lvl = Math.min(4, Math.max(1, b.level || 2));
              return '<h' + lvl + '>' + escapeHtml(b.text) + '</h' + lvl + '>';
            }
            if (b.type === 'quote') {
              return '<blockquote>' + escapeHtml(b.text) + (b.author ? '<div style="margin-top:4px;font-size:12px;">— ' + escapeHtml(b.author) + '</div>' : '') + '</blockquote>';
            }
            if (b.type === 'list') {
              var tag = b.ordered ? 'ol' : 'ul';
              var items = (b.items || []).map(function(it) { return '<li>' + escapeHtml(it) + '</li>'; }).join('');
              return '<' + tag + '>' + items + '</' + tag + '>';
            }
            if (b.type === 'code') return '<pre><code>' + escapeHtml(b.code) + '</code></pre>';
            if (b.type === 'image') {
              var cap = b.caption ? '<figcaption style="font-size:12px;color:#666;margin-top:4px;">' + escapeHtml(b.caption) + '</figcaption>' : '';
              var rawSrc = b.src || '';
              var isQr = (b.caption || '').indexOf('QR') >= 0 || (b.alt || '').indexOf('QR') >= 0;
              if (!isQr && rawSrc.indexOf('/api/v1/assets/') >= 0) {
                var cleanSrc = rawSrc.split('?')[0].replace(/\/$/, '');
                var origSrc = cleanSrc + '/original';
                var initSrc = _readerShowOriginal ? origSrc : cleanSrc;
                return '<figure><img src="' + escapeHtml(initSrc) + '" data-dither-src="' + escapeHtml(cleanSrc) + '" data-orig-src="' + escapeHtml(origSrc) + '" onerror="handleReaderImgError(this)" alt="' + escapeHtml(b.alt || '') + '" loading="lazy">' + cap + '</figure>';
              }
              return '<figure><img src="' + escapeHtml(rawSrc) + '" referrerpolicy="no-referrer" alt="' + escapeHtml(b.alt || '') + '" loading="lazy">' + cap + '</figure>';
            }
            if (b.type === 'link') {
              return '<p><a href="' + escapeHtml(b.url) + '" target="_blank" rel="noopener">' + escapeHtml(b.text || b.url) + '</a></p>';
            }
            if (b.type === 'horizontal_rule') return '<hr>';
            if (b.type === 'external_media') {
              return '<p>[' + escapeHtml(b.media_type || 'media') + '] <a href="' + escapeHtml(b.url) + '" target="_blank" rel="noopener">' + escapeHtml(b.title || b.url) + '</a></p>';
            }
            return '';
          }).join('');
        } else if (art.summary) {
          bodyEl.innerHTML = art.summary;
        } else {
          bodyEl.innerHTML = '<p style="color:#666;">暂无正文内容，可点击右上角“原文”查看。</p>';
        }
      } catch (e) {
        titleEl.textContent = '加载失败';
        bodyEl.innerHTML = '<p style="color:#d93025;">无法读取文章内容：' + escapeHtml(e.message || e) + '</p>';
      }
    }

    function toggleAddFeed() {
      var el = document.getElementById('addFeedForm');
      el.style.display = (el.style.display === 'none') ? 'block' : 'none';
    }
    async function triggerSyncNow() {
      if (!confirm("确定立即触发全量抓取与杂志编排刷新？")) return;
      try {
        const res = await fetch('/api/v1/sync/now', { method: 'POST' });
        const data = await res.json();
        alert("已触发更新：" + JSON.stringify(data));
        window.location.reload();
      } catch (e) {
        alert("触发失败: " + e);
      }
    }
  </script>
</body>
</html>
"""


@router.get("/", response_class=HTMLResponse)
@router.get("/admin", response_class=HTMLResponse)
async def admin_dashboard_endpoint(
    request: Request,
    session: AsyncSession = Depends(get_session),
):
    """Render PaperFeed Admin Web Dashboard."""
    config = request.app.state.config

    # Query Feeds & cached article counts per feed
    feed_stmt = select(Feed).order_by(Feed.id.desc())
    feeds = (await session.execute(feed_stmt)).scalars().all()
    feed_count = len(feeds)
    active_feed_count = sum(1 for f in feeds if f.is_active)

    count_stmt = (
        select(Article.feed_id, func.count(Article.id))
        .where(Article.status != "purged")
        .group_by(Article.feed_id)
    )
    article_counts = {fid: cnt for fid, cnt in (await session.execute(count_stmt)).all()}

    feed_rows = []
    for f in feeds:
        safe_title = html_lib.escape(f.title or "")
        safe_url = html_lib.escape(f.url or "")
        safe_cat = html_lib.escape(f.category or "默认")
        safe_err = html_lib.escape(f.last_error or "")
        cached_cnt = article_counts.get(f.id, 0)
        if not f.is_active:
            status_tag = '<span class="tag tag-yellow">已暂停</span>'
        elif f.fetch_status == "ok":
            status_tag = '<span class="tag tag-green">正常</span>'
        else:
            err_payload = html_lib.escape(json.dumps({
                "title": f.title,
                "url": f.url,
                "failure_count": f.failure_count,
                "proxy_policy": f.proxy_policy,
                "last_error": f.last_error,
            }, ensure_ascii=False))
            status_tag = (
                f'<button type="button" class="tag tag-red" '
                f'style="border:none;cursor:pointer;text-decoration:underline;" '
                f'title="点击查看错误详情: {safe_err}" '
                f'data-error="{err_payload}" onclick="openFeedErrorModal(this)">'
                f'失败({f.failure_count}) 查看</button>'
            )
        last_t = _format_local_time_html(f.last_fetched_at, "尚未抓取")
        feed_payload = html_lib.escape(json.dumps({
            "id": f.id,
            "url": f.url,
            "title": f.title,
            "category": f.category,
            "is_active": f.is_active,
            "proxy_policy": f.proxy_policy,
            "custom_proxy_url": f.custom_proxy_url,
        }, ensure_ascii=False))
        toggle_label = "暂停" if f.is_active else "启用"
        next_active = "false" if f.is_active else "true"
        js_title = html_lib.escape(json.dumps(f.title or "", ensure_ascii=False))
        feed_rows.append(f"""
          <tr>
            <td>{f.id}</td>
            <td><strong>{safe_title}</strong></td>
            <td style="max-width:260px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;" title="{safe_url}">{safe_url}</td>
            <td><span class="tag tag-blue">{safe_cat}</span></td>
            <td><strong>{cached_cnt}</strong> 篇</td>
            <td>{status_tag}</td>
            <td>{last_t}</td>
            <td style="white-space:nowrap;">
              <form method="POST" action="/admin/feeds/{f.id}/refresh" style="display:inline;">
                <button type="submit" class="btn" style="padding:3px 8px;font-size:12px;">刷新</button>
              </form>
              <button type="button" class="btn" style="padding:3px 8px;font-size:12px;background:#5f6368;" data-feed="{feed_payload}" onclick="openEditFeedModal(this)">编辑</button>
              <button type="button" class="btn" style="padding:3px 8px;font-size:12px;background:#e37400;" onclick="toggleFeedActive({f.id}, {next_active})">{toggle_label}</button>
              <button type="button" class="btn btn-red" style="padding:3px 8px;font-size:12px;" onclick="deleteFeed({f.id}, {js_title})">删除</button>
            </td>
          </tr>
        """)
    feed_rows_str = "".join(feed_rows) if feed_rows else "<tr><td colspan='8' style='text-align:center;'>暂无订阅源，请添加或导入 OPML</td></tr>"

    # Query Active Queue
    q_stmt = (
        select(ReadingQueue, Article, Feed)
        .join(Article, ReadingQueue.article_id == Article.id)
        .join(Feed, Article.feed_id == Feed.id)
        .where(ReadingQueue.sync_status != "removed")
        .order_by(ReadingQueue.priority.desc())
    )
    q_results = (await session.execute(q_stmt)).all()
    queue_count = len(q_results)
    queue_minutes = sum(art.estimated_reading_minutes for _, art, _ in q_results)

    queue_rows = []
    for q_item, art, f in q_results[:30]:
        pool_tag = f'<span class="tag tag-blue">{q_item.queue_type.upper()}</span>'
        pub_t = _format_local_time_html(art.published_at, "-")
        safe_title = html_lib.escape(art.title or "")
        safe_feed = html_lib.escape(f.title or "")
        queue_rows.append(f"""
          <tr>
            <td><strong>#{q_item.priority}</strong></td>
            <td><a href="javascript:void(0)" class="article-link" onclick="openArticleReader({art.id})">{safe_title}</a></td>
            <td>{safe_feed}</td>
            <td>{pub_t}</td>
            <td>{art.estimated_reading_minutes} 分钟</td>
            <td>{pool_tag}</td>
            <td><button type="button" class="btn" style="padding:3px 10px;font-size:12px;" onclick="openArticleReader({art.id})">阅读</button></td>
          </tr>
        """)
    queue_rows_str = "".join(queue_rows) if queue_rows else "<tr><td colspan='7' style='text-align:center;'>当前队列为空，请触发 Sync Now 编排</td></tr>"

    # Query Devices
    dev_stmt = select(Device).order_by(Device.id.desc())
    devices = (await session.execute(dev_stmt)).scalars().all()
    device_count = len(devices)

    device_rows = []
    for d in devices:
        status_tag = '<span class="tag tag-red">已撤销</span>' if d.is_revoked else '<span class="tag tag-green">正常</span>'
        last_t = _format_local_time_html(d.last_seen_at, "从未连接")
        device_rows.append(f"""
          <tr>
            <td>{d.id}</td>
            <td><code>{d.device_uid}</code></td>
            <td>{d.name}</td>
            <td>{status_tag}</td>
            <td>{last_t}</td>
            <td>
              <form method="POST" action="/admin/devices/{d.id}/revoke" style="display:inline;">
                <button type="submit" class="btn btn-red" style="padding:3px 8px;font-size:12px;">撤销凭证</button>
              </form>
            </td>
          </tr>
        """)
    device_rows_str = "".join(device_rows) if device_rows else "<tr><td colspan='6' style='text-align:center;'>尚无配对设备</td></tr>"

    html = (
        ADMIN_HTML_TEMPLATE.replace("__FEED_COUNT__", str(feed_count))
        .replace("__ACTIVE_FEED_COUNT__", str(active_feed_count))
        .replace("__QUEUE_MINUTES__", str(queue_minutes))
        .replace("__QUEUE_COUNT__", str(queue_count))
        .replace("__DEVICE_COUNT__", str(device_count))
        .replace("__PAIRING_CODE__", str(config.device.pairing_code))
        .replace("__MAX_ARTICLES_PER_FEED__", str(config.reading_queue.max_articles_per_feed))
        .replace("__TARGET_INVENTORY_MINUTES__", str(config.reading_queue.target_inventory_minutes))
        .replace("__FRESH_WINDOW_HOURS__", str(config.reading_queue.fresh_window_hours))
        .replace("__FRESH_RATIO__", f"{config.reading_queue.fresh_ratio:.2f}")
        .replace("__MAX_CONCURRENT_FETCHES__", str(config.feed_engine.max_concurrent_fetches))
        .replace("__MAX_CONCURRENT_ARTICLES__", str(config.article_engine.max_concurrent_articles))
        .replace("__MAX_CONCURRENT_DOWNLOADS__", str(config.media_engine.max_concurrent_downloads))
        .replace("__FEED_ROWS__", feed_rows_str)
        .replace("__QUEUE_ROWS__", queue_rows_str)
        .replace("__DEVICE_ROWS__", device_rows_str)
    )
    return HTMLResponse(content=html)


@router.post("/admin/settings/reading-queue")
async def admin_update_reading_queue_settings(
    request: Request,
    max_articles_per_feed: int = Form(...),
    target_inventory_minutes: int = Form(...),
    fresh_window_hours: int = Form(...),
    fresh_ratio: float = Form(...),
    rebalance: str = Form("0"),
    session: AsyncSession = Depends(get_session),
):
    """Update reading_queue settings in memory & persist to config.yaml."""
    config = request.app.state.config
    config.reading_queue.max_articles_per_feed = max(1, min(50, max_articles_per_feed))
    config.reading_queue.target_inventory_minutes = max(15, min(1440, target_inventory_minutes))
    config.reading_queue.fresh_window_hours = max(1, min(720, fresh_window_hours))
    config.reading_queue.fresh_ratio = max(0.1, min(1.0, float(fresh_ratio)))

    save_reading_queue_settings(config)

    if rebalance == "1":
        queue_service = getattr(request.app.state, "queue_service", None)
        if queue_service is not None:
            await queue_service.replenish_queue(session, device_id=None, force=True)

    return RedirectResponse(url="/admin", status_code=303)


@router.post("/admin/settings/concurrency")
async def admin_update_concurrency_settings(
    request: Request,
    max_concurrent_fetches: int = Form(...),
    max_concurrent_articles: int = Form(...),
    max_concurrent_downloads: int = Form(...),
):
    """Update concurrency settings in memory & persist to config.yaml."""
    config = request.app.state.config
    config.feed_engine.max_concurrent_fetches = max(1, min(32, max_concurrent_fetches))
    config.article_engine.max_concurrent_articles = max(1, min(20, max_concurrent_articles))
    config.media_engine.max_concurrent_downloads = max(1, min(20, max_concurrent_downloads))
    save_concurrency_settings(config)
    return RedirectResponse(url="/admin", status_code=303)


@router.post("/admin/feeds/add")
async def admin_add_feed_endpoint(
    url: str = Form(...),
    title: Optional[str] = Form(None),
    category: Optional[str] = Form(None),
    proxy_policy: str = Form("default"),
    custom_proxy_url: Optional[str] = Form(None),
    session: AsyncSession = Depends(get_session),
):
    """Add a new RSS/Atom feed from Admin Dashboard."""
    await FeedService.create_feed(
        session=session,
        url=url.strip(),
        title=title.strip() if title else url.strip(),
        category=category.strip() if category else None,
        proxy_policy=proxy_policy.strip() if proxy_policy else "default",
        custom_proxy_url=custom_proxy_url.strip() if custom_proxy_url else None,
    )
    return RedirectResponse(url="/admin", status_code=303)


@router.post("/admin/feeds/{feed_id}/refresh")
async def admin_refresh_feed_endpoint(
    feed_id: int,
    request: Request,
    session: AsyncSession = Depends(get_session),
):
    """Refresh single feed from Admin Dashboard."""
    fetcher = request.app.state.fetcher
    try:
        await FeedService.refresh_single_feed(
            session=session,
            feed_id=feed_id,
            fetcher=fetcher,
        )
    except Exception as e:
        logger.error("Failed to manually refresh feed %d: %s", feed_id, e)
    return RedirectResponse(url="/admin", status_code=303)


@router.post("/admin/opml/upload")
async def admin_upload_opml_endpoint(
    request: Request,
    file: UploadFile = File(...),
    session: AsyncSession = Depends(get_session),
):
    """Upload and import OPML file directly from Admin Dashboard."""
    content = await file.read()
    opml_xml = content.decode("utf-8", errors="replace")
    opml_result = parse_opml(opml_xml)
    await FeedService.import_opml(session=session, opml_result=opml_result)
    return RedirectResponse(url="/admin", status_code=303)


@router.post("/admin/devices/{device_id}/revoke")
async def admin_revoke_device_endpoint(
    device_id: int,
    request: Request,
    session: AsyncSession = Depends(get_session),
):
    """Revoke device token from Admin Dashboard."""
    sync_service = request.app.state.sync_service
    await sync_service.revoke_device(session, device_id=device_id)
    return RedirectResponse(url="/admin", status_code=303)


@router.post("/admin/storage/cleanup")
async def admin_storage_cleanup_endpoint(request: Request):
    """Manually trigger expired article & orphan media cleanup from Admin Dashboard."""
    cleanup_service = request.app.state.cleanup_service
    db_manager = request.app.state.db_manager
    return await cleanup_service.run_full_cleanup(db_manager.session_factory)
