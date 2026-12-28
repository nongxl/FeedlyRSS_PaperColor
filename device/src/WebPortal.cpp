#include "WebPortal.h"
#include "StorageManager.h"
#include "DirectRssEngine.h"
#include "SyncEngine.h"
#include "BookManager.h"
#include "HAL.h"
#include <WiFi.h>
#include <ArduinoJson.h>

static const byte DNS_PORT = 53;

// Embedded Single-Page Responsive Web Portal (100% self-contained, no external CDN dependencies)
static const char PROGMEM INDEX_HTML[] = R"rawliteral(<!DOCTYPE html>
<html lang="zh-CN">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0, maximum-scale=1.0, user-scalable=no">
  <title>PaperFeed 墨水屏无线管理</title>
  <style>
    :root {
      --primary: #2563eb;
      --primary-hover: #1d4ed8;
      --bg: #f8fafc;
      --card-bg: #ffffff;
      --text: #1e293b;
      --text-muted: #64748b;
      --border: #e2e8f0;
      --danger: #ef4444;
      --success: #10b981;
    }
    * { box-sizing: border-box; margin: 0; padding: 0; -webkit-tap-highlight-color: transparent; }
    body {
      font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
      background: var(--bg);
      color: var(--text);
      line-height: 1.5;
      padding-bottom: 40px;
    }
    header {
      background: #0f172a;
      color: #fff;
      padding: 16px 20px;
      position: sticky;
      top: 0;
      z-index: 50;
      box-shadow: 0 2px 4px rgba(0,0,0,0.1);
      display: flex;
      justify-content: space-between;
      align-items: center;
    }
    header h1 { font-size: 18px; font-weight: 700; letter-spacing: 0.5px; }
    header .status-tag {
      background: #10b981;
      color: #fff;
      font-size: 11px;
      font-weight: 600;
      padding: 3px 8px;
      border-radius: 999px;
    }
    .tabs {
      display: flex;
      background: #fff;
      border-bottom: 1px solid var(--border);
      position: sticky;
      top: 56px;
      z-index: 40;
      overflow-x: auto;
    }
    .tab-btn {
      flex: 1;
      padding: 12px 10px;
      text-align: center;
      font-size: 14px;
      font-weight: 600;
      color: var(--text-muted);
      border: none;
      background: none;
      cursor: pointer;
      white-space: nowrap;
      border-bottom: 2px solid transparent;
      transition: all 0.2s;
    }
    .tab-btn.active {
      color: var(--primary);
      border-bottom-color: var(--primary);
      background: #eff6ff;
    }
    .container { max-width: 680px; margin: 16px auto; padding: 0 16px; }
    .tab-pane { display: none; }
    .tab-pane.active { display: block; }
    .card {
      background: var(--card-bg);
      border-radius: 12px;
      border: 1px solid var(--border);
      padding: 18px;
      margin-bottom: 16px;
      box-shadow: 0 1px 3px rgba(0,0,0,0.02);
    }
    .card-title {
      font-size: 16px;
      font-weight: 700;
      margin-bottom: 12px;
      display: flex;
      justify-content: space-between;
      align-items: center;
    }
    .form-group { margin-bottom: 14px; }
    label { display: block; font-size: 13px; font-weight: 600; margin-bottom: 6px; color: #334155; }
    input[type="text"], input[type="password"], input[type="number"], select {
      width: 100%;
      padding: 10px 12px;
      border: 1px solid var(--border);
      border-radius: 8px;
      font-size: 14px;
      background: #fff;
      outline: none;
      transition: border 0.2s;
    }
    input:focus, select:focus { border-color: var(--primary); box-shadow: 0 0 0 2px rgba(37,99,235,0.1); }
    .btn {
      display: inline-flex;
      align-items: center;
      justify-content: center;
      padding: 10px 16px;
      border-radius: 8px;
      font-size: 14px;
      font-weight: 600;
      border: none;
      cursor: pointer;
      transition: background 0.2s;
      width: 100%;
    }
    .btn-primary { background: var(--primary); color: #fff; }
    .btn-primary:active { background: var(--primary-hover); }
    .btn-danger { background: var(--danger); color: #fff; }
    .btn-secondary { background: #e2e8f0; color: #334155; }
    .btn-sm { padding: 6px 10px; font-size: 12px; width: auto; }
    .feed-list, .book-list { list-style: none; margin-top: 10px; }
    .feed-item, .book-item {
      display: flex;
      justify-content: space-between;
      align-items: center;
      padding: 12px;
      border-radius: 8px;
      border: 1px solid var(--border);
      margin-bottom: 8px;
      background: #f8fafc;
    }
    .feed-info, .book-info { flex: 1; margin-right: 12px; min-width: 0; }
    .item-title { font-weight: 600; font-size: 14px; margin-bottom: 2px; }
    .item-sub { font-size: 12px; color: var(--text-muted); word-break: break-all; }
    .quick-tag {
      display: inline-block;
      background: #e0e7ff;
      color: #3730a3;
      font-size: 12px;
      padding: 4px 8px;
      border-radius: 6px;
      margin: 4px 4px 4px 0;
      cursor: pointer;
    }
    .progress-bar-bg {
      background: #e2e8f0;
      height: 8px;
      border-radius: 4px;
      overflow: hidden;
      margin-top: 8px;
      display: none;
    }
    .progress-bar-fg {
      background: var(--primary);
      height: 100%;
      width: 0%;
      transition: width 0.2s;
    }
    .badge {
      display: inline-block;
      padding: 2px 6px;
      border-radius: 4px;
      font-size: 11px;
      font-weight: 600;
      background: #e2e8f0;
      color: #334155;
    }
    .toast {
      position: fixed;
      bottom: 20px;
      left: 50%;
      transform: translateX(-50%);
      background: rgba(15,23,42,0.9);
      color: #fff;
      padding: 10px 18px;
      border-radius: 20px;
      font-size: 13px;
      z-index: 100;
      display: none;
    }
    .tip { font-size: 12px; color: var(--text-muted); margin-top: 4px; }
  </style>
</head>
<body>
  <header>
    <h1>PaperFeed 墨水屏管理</h1>
    <span class="status-tag">热点在线</span>
  </header>

  <nav class="tabs">
    <button class="tab-btn active" onclick="switchTab('tab-feeds')">📰 RSS 订阅</button>
    <button class="tab-btn" onclick="switchTab('tab-books')">📚 电子书传书</button>
    <button class="tab-btn" onclick="switchTab('tab-gallery')">🖼️ 电子相册</button>
    <button class="tab-btn" onclick="switchTab('tab-config')">⚙️ Wi-Fi 设置</button>
    <button class="tab-btn" onclick="switchTab('tab-system')">📊 设备状态</button>
  </nav>

  <div class="container">
    <!-- TAB 1: FEEDS -->
    <div id="tab-feeds" class="tab-pane active">
      <div class="card">
        <div class="card-title">
          <span>当前 RSS 订阅源</span>
          <div style="display:flex; gap:6px;">
            <button class="btn btn-secondary btn-sm" onclick="resetDefaultFeeds()">🔄 恢复预设源</button>
            <button class="btn btn-primary btn-sm" onclick="triggerDeviceSync()">⚡ 立即抓取更新</button>
          </div>
        </div>
        <div class="form-group" style="display:flex; flex-wrap:wrap; gap:10px; align-items:center;">
          <label style="margin:0; white-space:nowrap;">每源抓取:</label>
          <input type="number" id="feedMaxCount" min="1" max="50" value="15" style="width:72px;" onchange="saveFeedSettings()">
          <span style="font-size:12px; color:var(--text-muted);">篇</span>
          <label style="margin:0 0 0 8px; white-space:nowrap;">总缓存上限:</label>
          <input type="number" id="feedMaxTotal" min="20" max="300" value="100" style="width:78px;" onchange="saveFeedSettings()">
          <span style="font-size:12px; color:var(--text-muted);">篇</span>
        </div>
        <p class="tip" style="margin:-6px 0 8px;">完整抓取文章全部插图（单图上限 3 MB，超限将在原图处注明）；更新时自动保留未读与收藏文章。</p>
        <ul id="feedList" class="feed-list">
          <li style="text-align:center; padding:12px; color:var(--text-muted);">正在读取订阅源...</li>
        </ul>
      </div>

      <div class="card">
        <div class="card-title">新增 RSS 订阅</div>
        <div class="form-group">
          <label>订阅名称</label>
          <input type="text" id="newFeedTitle" placeholder="如：少数派精选">
        </div>
        <div class="form-group">
          <label>RSS 地址 (XML / Atom)</label>
          <input type="text" id="newFeedUrl" placeholder="https://...">
        </div>
        <div style="margin-bottom:12px;">
          <label>推荐常用源快速添加:</label>
          <div>
            <span class="quick-tag" onclick="quickFillFeed('知乎日报', 'https://zhihurss.miantiao.me/daily')">+ 知乎日报</span>
            <span class="quick-tag" onclick="quickFillFeed('少数派', 'https://sspai.com/feed')">+ 少数派</span>
            <span class="quick-tag" onclick="quickFillFeed('爱范儿', 'https://www.ifanr.com/feed')">+ 爱范儿</span>
            <span class="quick-tag" onclick="quickFillFeed('IT之家', 'https://www.ithome.com/rss/')">+ IT之家</span>
            <span class="quick-tag" onclick="quickFillFeed('极客公园', 'http://feeds.geekpark.net/')">+ 极客公园</span>
          </div>
        </div>
        <button class="btn btn-primary" onclick="addFeed()">添加订阅</button>
      </div>
    </div>

    <!-- TAB 2: BOOKS -->
    <div id="tab-books" class="tab-pane">
      <div class="card">
        <div class="card-title">无线上传电子书 (.epub / .txt)</div>
        <p class="tip" style="margin-bottom:12px;">无需拔插 SD 卡或数据线，直接将手机本地电子书发送至墨水屏 /books 目录。</p>
        <div class="form-group">
          <input type="file" id="bookFileInput" accept=".epub,.txt" style="display:none;" onchange="handleFileSelected()">
          <button class="btn btn-secondary" onclick="document.getElementById('bookFileInput').click()">📁 选择手机中的书籍文件</button>
        </div>
        <div id="selectedFileInfo" style="display:none; font-size:13px; margin-bottom:8px;">
          选中: <b id="selectedFileName"></b> (<span id="selectedFileSize"></span>)
        </div>
        <button id="uploadBtn" class="btn btn-primary" style="display:none;" onclick="uploadBook()">🚀 立即上传到墨水屏</button>
        <div id="uploadProgressBg" class="progress-bar-bg">
          <div id="uploadProgressFg" class="progress-bar-fg"></div>
        </div>
        <div id="uploadStatusText" style="font-size:12px; color:var(--text-muted); margin-top:4px; text-align:center;"></div>
      </div>

      <div class="card">
        <div class="card-title">
          <span>设备上的电子书</span>
          <button class="btn btn-secondary btn-sm" onclick="loadBooks()">刷新</button>
        </div>
        <ul id="bookList" class="book-list">
          <li style="text-align:center; padding:12px; color:var(--text-muted);">正在扫描书籍...</li>
        </ul>
      </div>
    </div>

    <!-- TAB 3: GALLERY (PHOTO FRAME) -->
    <div id="tab-gallery" class="tab-pane">
      <div class="card">
        <div class="card-title">无线上传相册照片 (.jpg / .png / .bmp)</div>
        <p class="tip" style="margin-bottom:12px;">
          推荐分辨率 <b>400 × 600</b>（竖屏全屏）。上传完成后，在设备首页长按【TOP键】唤出功能菜单，选择【电子相册】，墨水屏将全屏渲染该照片并彻底关机断电，化身永久桌面艺术摆件（0功耗）！
        </p>
        <div class="form-group">
          <input type="file" id="photoFileInput" accept=".jpg,.jpeg,.png,.bmp" style="display:none;" onchange="handlePhotoFileSelected()">
          <button class="btn btn-secondary" onclick="document.getElementById('photoFileInput').click()">📁 选择手机或电脑中的照片</button>
        </div>
        <div id="selectedPhotoInfo" style="display:none; font-size:13px; margin-bottom:8px;">
          选中: <b id="selectedPhotoName"></b> (<span id="selectedPhotoSize"></span>)
        </div>
        <button id="uploadPhotoBtn" class="btn btn-primary" style="display:none;" onclick="uploadPhoto()">🚀 立即上传到相册</button>
        <div id="uploadPhotoProgressBg" class="progress-bar-bg">
          <div id="uploadPhotoProgressFg" class="progress-bar-fg"></div>
        </div>
        <div id="uploadPhotoStatusText" style="font-size:12px; color:var(--text-muted); margin-top:4px; text-align:center;"></div>
      </div>

      <div class="card">
        <div class="card-title">
          <span>相册照片列表</span>
          <button class="btn btn-secondary btn-sm" onclick="loadPhotos()">刷新</button>
        </div>
        <ul id="photoList" class="book-list">
          <li style="text-align:center; padding:12px; color:var(--text-muted);">正在扫描相册...</li>
        </ul>
      </div>
    </div>

    <!-- TAB 4: CONFIG -->
    <div id="tab-config" class="tab-pane">
      <div class="card">
        <div class="card-title">
          <span>已记住的 Wi-Fi 网络</span>
          <span class="badge" id="wifiCountBadge">0 / 10</span>
        </div>
        <p class="tip" style="margin-bottom:10px;">设备每次联网会自动扫描并优选信号最强的已保存 Wi-Fi，更换地点无需重新配网。</p>
        <ul id="savedWifiList" class="feed-list">
          <li style="text-align:center; padding:12px; color:var(--text-muted);">正在读取已保存的 Wi-Fi...</li>
        </ul>
      </div>

      <div class="card">
        <div class="card-title">添加 / 更新 Wi-Fi 网络</div>
        <div class="form-group">
          <label>周围可用 Wi-Fi (点击扫描):</label>
          <div style="display:flex; gap:8px;">
            <select id="wifiScanSelect" onchange="onWifiSelectChanged()">
              <option value="">-- 点击右侧扫描周围 Wi-Fi --</option>
            </select>
            <button class="btn btn-secondary btn-sm" onclick="scanWifiNetworks()">🔍 扫描</button>
          </div>
        </div>
        <div class="form-group">
          <label>Wi-Fi 名称 (SSID)</label>
          <input type="text" id="cfgSsid" placeholder="输入家庭/公司/热点 Wi-Fi 名称">
        </div>
        <div class="form-group">
          <label>Wi-Fi 密码</label>
          <input type="password" id="cfgPassword" placeholder="无需密码可留空">
        </div>
        <button class="btn btn-primary" onclick="addWifiNetwork()">➕ 添加到已记住 Wi-Fi</button>
      </div>

      <div class="card">
        <div class="card-title">同步模式与每日自动唤醒更新</div>
        <div class="form-group">
          <label>每日自动唤醒频率 (静默后台更新，保留未读文章)</label>
          <select id="cfgAutoSyncPerDay">
            <option value="0">关闭自动唤醒</option>
            <option value="1">每天 1 次</option>
            <option value="2">每天 2 次 (推荐，如 07:00 / 19:00)</option>
            <option value="3">每天 3 次 (如 07:00 / 13:00 / 19:00)</option>
            <option value="4">每天 4 次 (如 07:00 / 12:00 / 17:00 / 22:00)</option>
          </select>
        </div>
        <div class="form-group">
          <label>每日首次唤醒时间 (小时, 0 ~ 23)</label>
          <input type="number" id="cfgAutoSyncStartHour" min="0" max="23" value="7">
          <p class="tip">休眠期间自动定时静默联网拉取新文章，不打扰当前阅读页；电量低于 15% 时自动跳过。</p>
        </div>
        <div class="form-group">
          <label>更新模式</label>
          <select id="cfgSyncMode">
            <option value="DIRECT_RSS">DIRECT_RSS (设备独立原生抓取，脱离电脑)</option>
            <option value="SERVER_SYNC">SERVER_SYNC (局域网 Python 服务端增强同步)</option>
          </select>
        </div>
        <div class="form-group" id="serverUrlGroup">
          <label>服务端地址 (仅在 SERVER_SYNC 模式下生效)</label>
          <input type="text" id="cfgServerUrl" placeholder="http://192.168.1.100:8000">
        </div>
        <button class="btn btn-primary" onclick="saveConfig()">保存同步与定时设置</button>
      </div>
    </div>

    <!-- TAB 4: SYSTEM -->
    <div id="tab-system" class="tab-pane">
      <div class="card">
        <div class="card-title">设备存储与硬件信息</div>
        <div style="margin-bottom:12px;">
          <div style="display:flex; justify-content:space-between; font-size:13px; margin-bottom:4px;">
            <span>SD 卡存储使用</span>
            <span id="sdSpaceText">读取中...</span>
          </div>
          <div class="progress-bar-bg" style="display:block;">
            <div id="sdSpaceFg" class="progress-bar-fg" style="background:#3b82f6;"></div>
          </div>
        </div>
        <div style="font-size:13px; color:#475569; line-height:1.8;">
          <div>🔋 电池电压 / 状态: <b id="statBattery">--</b></div>
          <div>📄 已缓存 RSS 文章: <b id="statArticleCount">--</b> 篇</div>
          <div>📚 电子书总数: <b id="statBookCount">--</b> 本</div>
          <div>⏱️ 开机运行时间: <b id="statUptime">--</b></div>
        </div>
      </div>

      <div class="card">
        <div class="card-title">文章存储维护</div>
        <p class="tip" style="margin-bottom:12px;">清空设备 SD 卡中缓存的 RSS 文章与封面插图，重置阅读目录并释放存储空间。</p>
        <button class="btn btn-danger" onclick="clearArticles()">清空已缓存文章与插图</button>
      </div>

      <div class="card" style="text-align:center;">
        <div style="font-size:14px; font-weight:600; margin-bottom:8px;">完成管理后返回墨水屏</div>
        <p class="tip" style="margin-bottom:12px;">您可以直接在墨水屏设备上按 [TOP] 键随时退出热点并恢复阅读。</p>
      </div>
    </div>
  </div>

  <div id="toast" class="toast"></div>

  <script>
    function showToast(msg) {
      const t = document.getElementById('toast');
      t.innerText = msg;
      t.style.display = 'block';
      setTimeout(() => { t.style.display = 'none'; }, 2500);
    }

    function switchTab(tabId) {
      document.querySelectorAll('.tab-pane').forEach(el => el.classList.remove('active'));
      document.querySelectorAll('.tab-btn').forEach(el => el.classList.remove('active'));
      document.getElementById(tabId).classList.add('active');
      const idx = ['tab-feeds', 'tab-books', 'tab-gallery', 'tab-config', 'tab-system'].indexOf(tabId);
      if (idx >= 0) document.querySelectorAll('.tab-btn')[idx].classList.add('active');
      if (tabId === 'tab-feeds') loadFeeds();
      if (tabId === 'tab-books') loadBooks();
      if (tabId === 'tab-gallery') loadPhotos();
      if (tabId === 'tab-config') loadConfig();
      if (tabId === 'tab-system') loadStatus();
    }

    // --- Feeds Management ---
    let g_feedsData = { max_articles_per_feed: 15, max_total_cached_articles: 100, download_images: true, feeds: [] };
    async function loadFeeds() {
      try {
        const res = await fetch('/api/feeds');
        g_feedsData = await res.json();
        document.getElementById('feedMaxCount').value = g_feedsData.max_articles_per_feed || 15;
        document.getElementById('feedMaxTotal').value = g_feedsData.max_total_cached_articles || 100;
        renderFeedList();
      } catch (e) {
        document.getElementById('feedList').innerHTML = '<li style="color:var(--danger); padding:10px;">读取订阅失败</li>';
      }
    }

    function renderFeedList() {
      const list = document.getElementById('feedList');
      if (!g_feedsData.feeds || g_feedsData.feeds.length === 0) {
        list.innerHTML = '<li style="text-align:center; padding:12px; color:var(--text-muted);">暂无订阅源，请在下方添加</li>';
        return;
      }
      list.innerHTML = g_feedsData.feeds.map(f => `
        <li class="feed-item">
          <div class="feed-info">
            <div class="item-title">${escapeHtml(f.title || '未命名订阅')}</div>
            <div class="item-sub">${escapeHtml(f.url)}</div>
          </div>
          <button class="btn btn-danger btn-sm" onclick="deleteFeed(${f.feed_id})">删除</button>
        </li>
      `).join('');
    }

    function quickFillFeed(title, url) {
      document.getElementById('newFeedTitle').value = title;
      document.getElementById('newFeedUrl').value = url;
    }

    async function addFeed() {
      const title = document.getElementById('newFeedTitle').value.trim();
      const url = document.getElementById('newFeedUrl').value.trim();
      if (!title || !url) return alert('请填写订阅名称和 RSS 地址');
      try {
        const res = await fetch('/api/feeds/add', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({ title, url })
        });
        const ret = await res.json();
        if (ret.status === 'ok') {
          showToast('添加订阅成功！');
          document.getElementById('newFeedTitle').value = '';
          document.getElementById('newFeedUrl').value = '';
          loadFeeds();
        } else {
          alert('添加失败: ' + (ret.msg || '未知错误'));
        }
      } catch (e) { alert('请求出错: ' + e); }
    }

    async function deleteFeed(feedId) {
      if (!confirm('确定删除此 RSS 订阅源吗？')) return;
      try {
        const res = await fetch('/api/feeds/delete', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({ feed_id: feedId })
        });
        const ret = await res.json();
        if (ret.status === 'ok') {
          showToast('已删除订阅');
          loadFeeds();
        }
      } catch (e) { alert('删除出错: ' + e); }
    }

    async function resetDefaultFeeds() {
      if (!confirm('确定将订阅源恢复为固件内置的精选预设模板吗？（现有修改将被覆盖）')) return;
      try {
        const res = await fetch('/api/feeds/reset', { method: 'POST' });
        const ret = await res.json();
        if (ret.status === 'ok') {
          showToast('已恢复内置预设源模板！');
          loadFeeds();
        } else {
          alert('恢复失败');
        }
      } catch (e) { alert('请求出错: ' + e); }
    }

    async function saveFeedSettings() {
      const maxCount = Math.max(1, Math.min(50, parseInt(document.getElementById('feedMaxCount').value) || 15));
      const maxTotal = Math.max(20, Math.min(300, parseInt(document.getElementById('feedMaxTotal').value) || 100));
      g_feedsData.max_articles_per_feed = maxCount;
      g_feedsData.max_total_cached_articles = maxTotal;
      try {
        await fetch('/api/feeds/save', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify(g_feedsData)
        });
        showToast(`已保存: 每源${maxCount}篇 / 总缓存上限${maxTotal}篇`);
      } catch (e) {}
    }

    async function triggerDeviceSync() {
      try {
        const res = await fetch('/api/sync/trigger', { method: 'POST' });
        const ret = await res.json();
        alert('抓取指令已登记！在设备上按下 [TOP] 退出热点后，墨水屏将自动连接 Wi-Fi 并抓取最新资讯。');
      } catch (e) { alert('触发失败: ' + e); }
    }

    // --- Books Management ---
    let selectedFile = null;
    function handleFileSelected() {
      const input = document.getElementById('bookFileInput');
      if (input.files && input.files[0]) {
        selectedFile = input.files[0];
        document.getElementById('selectedFileName').innerText = selectedFile.name;
        document.getElementById('selectedFileSize').innerText = (selectedFile.size / 1024 / 1024).toFixed(2) + ' MB';
        document.getElementById('selectedFileInfo').style.display = 'block';
        document.getElementById('uploadBtn').style.display = 'block';
      }
    }

    function uploadBook() {
      if (!selectedFile) return;
      const formData = new FormData();
      formData.append('file', selectedFile);

      const xhr = new XMLHttpRequest();
      xhr.open('POST', '/api/books/upload', true);

      const bg = document.getElementById('uploadProgressBg');
      const fg = document.getElementById('uploadProgressFg');
      const statusText = document.getElementById('uploadStatusText');
      const uploadBtn = document.getElementById('uploadBtn');

      bg.style.display = 'block';
      uploadBtn.disabled = true;
      statusText.innerText = '正在上传书籍到墨水屏...';

      xhr.upload.onprogress = function(e) {
        if (e.lengthComputable) {
          const percent = Math.round((e.loaded / e.total) * 100);
          fg.style.width = percent + '%';
          statusText.innerText = `正在传输: ${percent}% (${(e.loaded/1024/1024).toFixed(2)} MB / ${(e.total/1024/1024).toFixed(2)} MB)`;
        }
      };

      xhr.onload = function() {
        uploadBtn.disabled = false;
        if (xhr.status === 200) {
          showToast('书籍上传成功！');
          statusText.innerText = '上传成功！已存入 SD 卡 /books 目录。';
          document.getElementById('bookFileInput').value = '';
          document.getElementById('selectedFileInfo').style.display = 'none';
          uploadBtn.style.display = 'none';
          setTimeout(() => { bg.style.display = 'none'; fg.style.width = '0%'; }, 2000);
          loadBooks();
        } else {
          statusText.innerText = '上传失败，错误码: ' + xhr.status;
          alert('上传失败: ' + xhr.responseText);
        }
      };

      xhr.onerror = function() {
        uploadBtn.disabled = false;
        statusText.innerText = '网络连接出错';
        alert('传输异常中断');
      };

      xhr.send(formData);
    }

    async function loadBooks() {
      const list = document.getElementById('bookList');
      try {
        const res = await fetch('/api/books');
        const books = await res.json();
        if (!books || books.length === 0) {
          list.innerHTML = '<li style="text-align:center; padding:12px; color:var(--text-muted);">SD 卡暂无电子书</li>';
          return;
        }
        list.innerHTML = books.map(b => `
          <li class="book-item">
            <div class="book-info">
              <div class="item-title">${escapeHtml(b.filename)}</div>
              <div class="item-sub">${b.size_str} &nbsp;·&nbsp; ${b.ext.toUpperCase()}</div>
            </div>
            <button class="btn btn-danger btn-sm" onclick="deleteBook('${escapeHtml(b.filename)}')">删除</button>
          </li>
        `).join('');
      } catch (e) {
        list.innerHTML = '<li style="color:var(--danger); padding:10px;">扫描书籍列表失败</li>';
      }
    }

    async function deleteBook(filename) {
      if (!confirm(`确定在墨水屏上删除电子书 "${filename}" 吗？`)) return;
      try {
        const res = await fetch('/api/books/delete', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({ filename })
        });
        const ret = await res.json();
        if (ret.status === 'ok') {
          showToast('已删除书籍');
          loadBooks();
        }
      } catch (e) { alert('删除书籍出错: ' + e); }
    }

    // --- Photo Gallery Management ---
    let g_selectedPhotoFile = null;

    function handlePhotoFileSelected() {
      const input = document.getElementById('photoFileInput');
      if (input.files && input.files.length > 0) {
        g_selectedPhotoFile = input.files[0];
        document.getElementById('selectedPhotoName').innerText = g_selectedPhotoFile.name;
        document.getElementById('selectedPhotoSize').innerText = (g_selectedPhotoFile.size / 1024).toFixed(1) + ' KB';
        document.getElementById('selectedPhotoInfo').style.display = 'block';
        document.getElementById('uploadPhotoBtn').style.display = 'block';
      }
    }

    function uploadPhoto() {
      if (!g_selectedPhotoFile) return;
      const file = g_selectedPhotoFile;
      const progressBg = document.getElementById('uploadPhotoProgressBg');
      const progressFg = document.getElementById('uploadPhotoProgressFg');
      const statusText = document.getElementById('uploadPhotoStatusText');
      const uploadBtn = document.getElementById('uploadPhotoBtn');

      uploadBtn.disabled = true;
      progressBg.style.display = 'block';
      progressFg.style.width = '0%';
      statusText.innerText = '正在上传照片...';

      const xhr = new XMLHttpRequest();
      xhr.open('POST', '/api/photos/upload', true);

      xhr.upload.onprogress = (e) => {
        if (e.lengthComputable) {
          const pct = Math.round((e.loaded / e.total) * 100);
          progressFg.style.width = pct + '%';
          statusText.innerText = `上传中: ${pct}% (${(e.loaded / 1024).toFixed(0)} / ${(e.total / 1024).toFixed(0)} KB)`;
        }
      };

      xhr.onload = () => {
        uploadBtn.disabled = false;
        if (xhr.status === 200) {
          statusText.innerText = '✅ 照片上传成功！已自动设为当前展示照片。';
          showToast('照片上传成功');
          document.getElementById('photoFileInput').value = '';
          document.getElementById('selectedPhotoInfo').style.display = 'none';
          uploadBtn.style.display = 'none';
          setTimeout(() => { progressBg.style.display = 'none'; statusText.innerText = ''; }, 3000);
          loadPhotos();
        } else {
          statusText.innerText = '❌ 上传失败: HTTP ' + xhr.status;
          alert('上传失败: ' + xhr.statusText);
        }
      };

      xhr.onerror = () => {
        uploadBtn.disabled = false;
        statusText.innerText = '❌ 网络通信异常，上传中断';
        alert('网络通信异常，请重试');
      };

      const formData = new FormData();
      formData.append('file', file, file.name);
      xhr.send(formData);
    }

    async function loadPhotos() {
      const list = document.getElementById('photoList');
      try {
        const res = await fetch('/api/photos');
        const photos = await res.json();
        if (!photos || photos.length === 0) {
          list.innerHTML = '<li style="text-align:center; padding:12px; color:var(--text-muted);">暂无照片，请在上方上传 (推荐 400x600 竖屏)</li>';
          return;
        }
        list.innerHTML = photos.map(p => `
          <li class="book-item">
            <div class="book-info">
              <div class="item-title">${escapeHtml(p.filename)} ${p.is_active ? '<span class="status-tag" style="background:#22c55e; margin-left:6px;">当前展示</span>' : ''}</div>
              <div class="item-sub">${p.size_str}</div>
            </div>
            <div style="display:flex; gap:6px;">
              ${!p.is_active ? `<button class="btn btn-secondary btn-sm" onclick="selectPhoto('${escapeHtml(p.filename)}')">设为展示</button>` : ''}
              <button class="btn btn-danger btn-sm" onclick="deletePhoto('${escapeHtml(p.filename)}')">删除</button>
            </div>
          </li>
        `).join('');
      } catch (e) {
        list.innerHTML = '<li style="color:var(--danger); padding:10px;">扫描相册列表失败</li>';
      }
    }

    async function selectPhoto(filename) {
      try {
        const res = await fetch('/api/photos/select', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({ filename })
        });
        const ret = await res.json();
        if (ret.status === 'ok') {
          showToast('已设为相册展示照片');
          loadPhotos();
        }
      } catch (e) { alert('设为展示照片出错: ' + e); }
    }

    async function deletePhoto(filename) {
      if (!confirm(`确定在墨水屏上删除照片 "${filename}" 吗？`)) return;
      try {
        const res = await fetch('/api/photos/delete', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({ filename })
        });
        const ret = await res.json();
        if (ret.status === 'ok') {
          showToast('已删除照片');
          loadPhotos();
        }
      } catch (e) { alert('删除照片出错: ' + e); }
    }

    // --- Wi-Fi & Config ---
    let g_savedWifis = [];
    async function loadConfig() {
      try {
        const res = await fetch('/api/config');
        const cfg = await res.json();
        g_savedWifis = Array.isArray(cfg.wifi_networks) ? cfg.wifi_networks : [];
        if (g_savedWifis.length === 0 && cfg.wifi_ssid && cfg.wifi_ssid !== 'YOUR_WIFI_SSID') {
          g_savedWifis = [{ ssid: cfg.wifi_ssid, password: cfg.wifi_password || '' }];
        }
        renderSavedWifis();
        document.getElementById('cfgSyncMode').value = cfg.sync_mode || 'DIRECT_RSS';
        document.getElementById('cfgServerUrl').value = cfg.server_url || 'http://192.168.1.100:8000';
        const perDay = (cfg.auto_sync_enabled === false) ? 0 : (cfg.auto_sync_per_day !== undefined ? cfg.auto_sync_per_day : 2);
        document.getElementById('cfgAutoSyncPerDay').value = String(perDay);
        document.getElementById('cfgAutoSyncStartHour').value = (cfg.auto_sync_start_hour !== undefined) ? cfg.auto_sync_start_hour : 7;
      } catch (e) {}
    }

    function renderSavedWifis() {
      const list = document.getElementById('savedWifiList');
      document.getElementById('wifiCountBadge').innerText = `${g_savedWifis.length} / 10`;
      if (!g_savedWifis || g_savedWifis.length === 0) {
        list.innerHTML = '<li style="text-align:center; padding:12px; color:var(--text-muted);">暂未保存任何 Wi-Fi，请在下方添加</li>';
        return;
      }
      list.innerHTML = g_savedWifis.map((w, idx) => `
        <li class="feed-item">
          <div class="feed-info">
            <div class="item-title">${escapeHtml(w.ssid)} ${idx === 0 ? '<span class="badge" style="background:#dbeafe; color:#1d4ed8; margin-left:6px;">优先</span>' : ''}</div>
            <div class="item-sub">${w.password ? '已保存密码' : '无密码开放网络'}</div>
          </div>
          <button class="btn btn-danger btn-sm" onclick="deleteWifiNetwork(${idx})">删除</button>
        </li>
      `).join('');
    }

    async function addWifiNetwork() {
      const ssid = document.getElementById('cfgSsid').value.trim();
      const password = document.getElementById('cfgPassword').value;
      if (!ssid) return alert('请输入 Wi-Fi 名称 (SSID)');
      try {
        const res = await fetch('/api/wifi/add', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({ ssid, password })
        });
        const ret = await res.json();
        if (ret.status === 'ok') {
          showToast('已记住 Wi-Fi: ' + ssid);
          document.getElementById('cfgSsid').value = '';
          document.getElementById('cfgPassword').value = '';
          loadConfig();
        } else {
          alert('保存失败: ' + (ret.msg || '未知错误'));
        }
      } catch (e) { alert('请求出错: ' + e); }
    }

    async function deleteWifiNetwork(idx) {
      const target = g_savedWifis[idx];
      if (!target) return;
      if (!confirm(`确定删除已记住的 Wi-Fi "${target.ssid}" 吗？`)) return;
      try {
        const res = await fetch('/api/wifi/delete', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({ ssid: target.ssid })
        });
        const ret = await res.json();
        if (ret.status === 'ok') {
          showToast('已删除 Wi-Fi');
          loadConfig();
        }
      } catch (e) { alert('删除出错: ' + e); }
    }

    async function scanWifiNetworks() {
      const sel = document.getElementById('wifiScanSelect');
      sel.innerHTML = '<option value="">正在扫描无线网络，请稍候...</option>';
      try {
        const res = await fetch('/api/wifi/scan');
        const list = await res.json();
        if (!list || list.length === 0) {
          sel.innerHTML = '<option value="">未发现 Wi-Fi 网络</option>';
          return;
        }
        sel.innerHTML = '<option value="">-- 选择扫描到的 Wi-Fi --</option>' +
          list.map(w => `<option value="${escapeHtml(w.ssid)}">${escapeHtml(w.ssid)} (${w.rssi} dBm)</option>`).join('');
      } catch (e) {
        sel.innerHTML = '<option value="">扫描失败，请重试</option>';
      }
    }

    function onWifiSelectChanged() {
      const sel = document.getElementById('wifiScanSelect');
      if (sel.value) {
        document.getElementById('cfgSsid').value = sel.value;
      }
    }

    async function saveConfig() {
      const sync_mode = document.getElementById('cfgSyncMode').value;
      const server_url = document.getElementById('cfgServerUrl').value.trim();
      const perDay = parseInt(document.getElementById('cfgAutoSyncPerDay').value) || 0;
      const startHour = Math.max(0, Math.min(23, parseInt(document.getElementById('cfgAutoSyncStartHour').value) || 7));

      try {
        const res = await fetch('/api/config', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({
            sync_mode: sync_mode,
            server_url: server_url,
            auto_sync_enabled: perDay > 0,
            auto_sync_per_day: perDay,
            auto_sync_start_hour: startHour
          })
        });
        const ret = await res.json();
        if (ret.status === 'ok') {
          showToast('同步与定时设置已保存！');
        } else {
          alert('保存失败: ' + ret.msg);
        }
      } catch (e) { alert('请求出错: ' + e); }
    }

    // --- Status & System ---
    async function loadStatus() {
      try {
        const res = await fetch('/api/status');
        const st = await res.json();
        const totalMb = (st.sd_total_bytes / 1024 / 1024).toFixed(0);
        const usedMb = (st.sd_used_bytes / 1024 / 1024).toFixed(0);
        const percent = Math.min(100, Math.round((st.sd_used_bytes / st.sd_total_bytes) * 100)) || 0;

        document.getElementById('sdSpaceText').innerText = `${usedMb} MB / ${totalMb} MB (${percent}%)`;
        document.getElementById('sdSpaceFg').style.width = percent + '%';

        document.getElementById('statBattery').innerText = `${st.battery_mv} mV (${st.battery_level}%)`;
        document.getElementById('statArticleCount').innerText = st.article_count;
        document.getElementById('statBookCount').innerText = st.book_count;
        document.getElementById('statUptime').innerText = st.uptime_str;
      } catch (e) {}
    }

    async function clearArticles() {
      if (!confirm('警告：确定清空 SD 卡已保存的所有 RSS 缓存文章与封面图吗？')) return;
      try {
        const res = await fetch('/api/articles/clear', { method: 'POST' });
        const ret = await res.json();
        if (ret.status === 'ok') {
          showToast('已清空历史文章');
          loadStatus();
        }
      } catch (e) { alert('清理失败: ' + e); }
    }

    function escapeHtml(str) {
      if (!str) return '';
      return str.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
    }

    window.onload = function() {
      loadFeeds();
    };
  </script>
</body>
</html>)rawliteral";

WebPortal& WebPortal::getInstance() {
    static WebPortal instance;
    return instance;
}

WebPortal::WebPortal() : _server(80) {}

WebPortal::~WebPortal() {
    stop();
}

bool WebPortal::start(const DeviceConfig& config) {
    if (_running) return true;

    Serial.println("[WebPortal] Starting SoftAP Portal...");
    StorageManager::getInstance().ensureMounted();

    // 1. Configure WiFi as AP_STA so we can host AP while optionally scanning STA networks
    WiFi.mode(WIFI_AP_STA);
    IPAddress apIP(192, 168, 4, 1);
    IPAddress netMsk(255, 255, 255, 0);

    WiFi.softAPConfig(apIP, apIP, netMsk);
    bool apOk = WiFi.softAP(_apSSID.c_str(), nullptr); // Open AP (no password for quick phone access)
    if (!apOk) {
        Serial.println("[WebPortal] Failed to start SoftAP!");
        return false;
    }

    _apIP = WiFi.softAPIP().toString();
    Serial.printf("[WebPortal] SoftAP started: SSID='%s', IP=%s\n", _apSSID.c_str(), _apIP.c_str());

    // 2. Start Captive Portal DNS Server on port 53 (redirect all domain queries to 192.168.4.1)
    _dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
    _dnsServer.start(DNS_PORT, "*", apIP);

    // 3. Register HTTP Routes & start server
    setupRoutes();
    _server.begin();

    _triggerSyncOnExit = false;
    _running = true;
    Serial.println("[WebPortal] HTTP Server & DNS Captive Portal initialized.");
    return true;
}

void WebPortal::stop() {
    if (!_running) return;

    Serial.println("[WebPortal] Stopping SoftAP Portal...");
    _server.stop();
    _dnsServer.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    _running = false;
    Serial.println("[WebPortal] Portal stopped.");
}

void WebPortal::handleClient() {
    if (!_running) return;
    _dnsServer.processNextRequest();
    _server.handleClient();
}

int WebPortal::getConnectedClients() const {
    if (!_running) return 0;
    return WiFi.softAPgetStationNum();
}

void WebPortal::setupRoutes() {
    // 1. Root & Captive Portal URLs
    _server.on("/", HTTP_GET, [this]() { handleRoot(); });
    _server.on("/generate_204", HTTP_GET, [this]() { handleCaptivePortal(); }); // Android captive portal
    _server.on("/hotspot-detect.html", HTTP_GET, [this]() { handleCaptivePortal(); }); // Apple captive portal
    _server.on("/ncsi.txt", HTTP_GET, [this]() { handleCaptivePortal(); }); // Windows
    _server.on("/connecttest.txt", HTTP_GET, [this]() { handleCaptivePortal(); });
    _server.on("/canonical.html", HTTP_GET, [this]() { handleCaptivePortal(); });

    // 2. Feeds API
    _server.on("/api/feeds", HTTP_GET, [this]() { handleApiGetFeeds(); });
    _server.on("/api/feeds/save", HTTP_POST, [this]() { handleApiSaveFeeds(); });
    _server.on("/api/feeds/add", HTTP_POST, [this]() { handleApiAddFeed(); });
    _server.on("/api/feeds/delete", HTTP_POST, [this]() { handleApiDeleteFeed(); });
    _server.on("/api/feeds/reset", HTTP_POST, [this]() { handleApiResetFeeds(); });
    _server.on("/api/sync/trigger", HTTP_POST, [this]() { handleApiTriggerSync(); });

    // 3. Config API
    _server.on("/api/config", HTTP_GET, [this]() { handleApiGetConfig(); });
    _server.on("/api/config", HTTP_POST, [this]() { handleApiSaveConfig(); });
    _server.on("/api/wifi/scan", HTTP_GET, [this]() { handleApiWifiScan(); });
    _server.on("/api/wifi/add", HTTP_POST, [this]() { handleApiWifiAdd(); });
    _server.on("/api/wifi/delete", HTTP_POST, [this]() { handleApiWifiDelete(); });

    // 4. Books API (Wireless File Transfer)
    _server.on("/api/books", HTTP_GET, [this]() { handleApiGetBooks(); });
    _server.on("/api/books/delete", HTTP_POST, [this]() { handleApiDeleteBook(); });
    _server.on("/api/books/upload", HTTP_POST,
        [this]() {
            // Upload complete handler
            _server.send(200, "application/json", "{\"status\":\"ok\"}");
        },
        [this]() {
            handleBookUpload();
        }
    );

    // 5. Photos API (Photo Frame / Gallery)
    _server.on("/api/photos", HTTP_GET, [this]() { handleApiGetPhotos(); });
    _server.on("/api/photos/delete", HTTP_POST, [this]() { handleApiDeletePhoto(); });
    _server.on("/api/photos/select", HTTP_POST, [this]() { handleApiSelectPhoto(); });
    _server.on("/api/photos/upload", HTTP_POST,
        [this]() {
            _server.send(200, "application/json", "{\"status\":\"ok\"}");
        },
        [this]() {
            handlePhotoUpload();
        }
    );

    // 6. System & Articles API
    _server.on("/api/status", HTTP_GET, [this]() { handleApiGetStatus(); });
    _server.on("/api/articles/clear", HTTP_POST, [this]() { handleApiClearArticles(); });

    // 6. Fallback Catch-all for Captive Portal
    _server.onNotFound([this]() { handleNotFound(); });
}

void WebPortal::handleRoot() {
    _server.sendHeader("Cache-Control", "no-cache, no-store, must-revalidate");
    _server.send(200, "text/html", INDEX_HTML);
}

void WebPortal::handleCaptivePortal() {
    _server.sendHeader("Location", "http://192.168.4.1/", true);
    _server.send(302, "text/plain", "");
}

void WebPortal::handleNotFound() {
    String host = _server.hostHeader();
    if (host != "192.168.4.1") {
        _server.sendHeader("Location", "http://192.168.4.1/", true);
        _server.send(302, "text/plain", "");
        return;
    }
    _server.send(404, "text/plain", "Not Found");
}

// -------------------------------------------------------------
// Feeds API
// -------------------------------------------------------------
void WebPortal::handleApiGetFeeds() {
    StorageManager& storage = StorageManager::getInstance();
    String content = storage.readString(StorageManager::PATH_FEEDS_CONFIG);
    if (content.length() == 0) {
        // SD card does not have feeds.json -> create template with curated defaults immediately
        Serial.println("[WebPortal] feeds.json missing on SD card, creating from curated template...");
        DirectRssEngine::getInstance().resetToDefaultFeeds();
        content = storage.readString(StorageManager::PATH_FEEDS_CONFIG);
    }
    _server.send(200, "application/json", content);
}

void WebPortal::handleApiResetFeeds() {
    Serial.println("[WebPortal] Resetting feeds to curated default template...");
    DirectRssEngine::getInstance().resetToDefaultFeeds();
    _server.send(200, "application/json", "{\"status\":\"ok\"}");
}

void WebPortal::handleApiSaveFeeds() {
    if (!_server.hasArg("plain")) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Missing body\"}");
        return;
    }
    String body = _server.arg("plain");
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);
    if (err) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Invalid JSON\"}");
        return;
    }

    StorageManager& storage = StorageManager::getInstance();
    bool ok = storage.atomicWriteJson(StorageManager::PATH_FEEDS_CONFIG, doc, true);
    if (ok) {
        DirectRssEngine::getInstance().loadFeedsConfig();
        _server.send(200, "application/json", "{\"status\":\"ok\"}");
    } else {
        _server.send(500, "application/json", "{\"status\":\"error\",\"msg\":\"Failed to write feeds.json\"}");
    }
}

void WebPortal::handleApiAddFeed() {
    if (!_server.hasArg("plain")) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Missing body\"}");
        return;
    }
    JsonDocument doc;
    deserializeJson(doc, _server.arg("plain"));

    String title = doc["title"] | "";
    String url = doc["url"] | "";
    if (url.length() == 0) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"URL required\"}");
        return;
    }

    StorageManager& storage = StorageManager::getInstance();
    JsonDocument configDoc;
    String content = storage.readString(StorageManager::PATH_FEEDS_CONFIG);
    if (content.length() > 0) {
        deserializeJson(configDoc, content);
    }

    int maxArticles = configDoc["max_articles_per_feed"] | 15;
    configDoc["max_articles_per_feed"] = maxArticles;
    configDoc["max_total_cached_articles"] = configDoc["max_total_cached_articles"] | 100;
    configDoc["download_images"] = true;

    JsonArray arr = configDoc["feeds"].is<JsonArray>() ? configDoc["feeds"].as<JsonArray>() : configDoc["feeds"].to<JsonArray>();

    // Generate unique ID
    uint32_t maxId = 1000;
    for (JsonObject o : arr) {
        uint32_t fid = o["feed_id"] | 0;
        if (fid > maxId) maxId = fid;
    }
    JsonObject newFeed = arr.add<JsonObject>();
    newFeed["feed_id"] = maxId + 1;
    newFeed["title"] = title.length() > 0 ? title : "未命名订阅";
    newFeed["url"] = url;

    bool ok = storage.atomicWriteJson(StorageManager::PATH_FEEDS_CONFIG, configDoc, true);
    if (ok) {
        DirectRssEngine::getInstance().loadFeedsConfig();
        _server.send(200, "application/json", "{\"status\":\"ok\"}");
    } else {
        _server.send(500, "application/json", "{\"status\":\"error\",\"msg\":\"Save failed\"}");
    }
}

void WebPortal::handleApiDeleteFeed() {
    if (!_server.hasArg("plain")) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Missing body\"}");
        return;
    }
    JsonDocument req;
    deserializeJson(req, _server.arg("plain"));
    uint32_t targetId = req["feed_id"] | 0;

    StorageManager& storage = StorageManager::getInstance();
    String content = storage.readString(StorageManager::PATH_FEEDS_CONFIG);
    if (content.length() == 0) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Feeds empty\"}");
        return;
    }

    JsonDocument doc;
    deserializeJson(doc, content);
    JsonArray arr = doc["feeds"].as<JsonArray>();
    JsonDocument newDoc;
    newDoc["max_articles_per_feed"] = doc["max_articles_per_feed"] | 15;
    newDoc["max_total_cached_articles"] = doc["max_total_cached_articles"] | 100;
    newDoc["download_images"] = doc["download_images"] | true;
    newDoc["http_timeout_ms"] = doc["http_timeout_ms"] | 15000;
    JsonArray newArr = newDoc["feeds"].to<JsonArray>();

    for (JsonObject o : arr) {
        uint32_t fid = o["feed_id"] | 0;
        if (fid != targetId) {
            newArr.add(o);
        }
    }

    storage.atomicWriteJson(StorageManager::PATH_FEEDS_CONFIG, newDoc, true);
    DirectRssEngine::getInstance().loadFeedsConfig();
    _server.send(200, "application/json", "{\"status\":\"ok\"}");
}

void WebPortal::handleApiTriggerSync() {
    _triggerSyncOnExit = true;
    _server.send(200, "application/json", "{\"status\":\"ok\",\"msg\":\"Sync queued upon exit\"}");
}

// -------------------------------------------------------------
// Config & Wi-Fi API
// -------------------------------------------------------------
void WebPortal::handleApiGetConfig() {
    StorageManager& storage = StorageManager::getInstance();
    String content = storage.readString(StorageManager::PATH_CONFIG);
    if (content.length() == 0) {
        DeviceConfig defaultCfg;
        content = defaultCfg.toJson();
    }
    _server.send(200, "application/json", content);
}

void WebPortal::handleApiSaveConfig() {
    if (!_server.hasArg("plain")) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Missing body\"}");
        return;
    }
    String body = _server.arg("plain");
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);
    if (err) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Invalid JSON\"}");
        return;
    }

    StorageManager& storage = StorageManager::getInstance();
    String currentContent = storage.readString(StorageManager::PATH_CONFIG);
    DeviceConfig cfg;
    cfg.fromJson(currentContent);

    if (doc["wifi_ssid"].is<const char*>()) {
        String ssid = doc["wifi_ssid"].as<String>();
        String pwd = doc["wifi_password"] | "";
        cfg.addOrUpdateWifi(ssid, pwd, true);
    }
    if (doc["sync_mode"].is<const char*>()) cfg.sync_mode = doc["sync_mode"].as<String>();
    if (doc["server_url"].is<const char*>()) cfg.server_url = doc["server_url"].as<String>();
    if (doc["auto_sync_enabled"].is<bool>()) cfg.auto_sync_enabled = doc["auto_sync_enabled"].as<bool>();
    if (doc["auto_sync_per_day"].is<int>()) {
        int v = doc["auto_sync_per_day"].as<int>();
        if (v < 0) v = 0;
        if (v > 4) v = 4;
        cfg.auto_sync_per_day = (uint8_t)v;
        if (v == 0) cfg.auto_sync_enabled = false;
    }
    if (doc["auto_sync_start_hour"].is<int>()) {
        int h = doc["auto_sync_start_hour"].as<int>();
        if (h < 0) h = 0;
        if (h > 23) h = 23;
        cfg.auto_sync_start_hour = (uint8_t)h;
    }

    bool ok = storage.atomicWriteString(StorageManager::PATH_CONFIG, cfg.toJson());
    if (ok) {
        DirectRssEngine::getInstance().setDeviceConfig(cfg);
        SyncEngine::getInstance().setConfig(cfg);
        _server.send(200, "application/json", "{\"status\":\"ok\"}");
    } else {
        _server.send(500, "application/json", "{\"status\":\"error\",\"msg\":\"Failed to write config.json\"}");
    }
}

void WebPortal::handleApiWifiAdd() {
    if (!_server.hasArg("plain")) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Missing body\"}");
        return;
    }
    JsonDocument doc;
    if (deserializeJson(doc, _server.arg("plain"))) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Invalid JSON\"}");
        return;
    }
    String ssid = doc["ssid"] | "";
    String password = doc["password"] | "";
    ssid.trim();
    if (ssid.length() == 0) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"SSID required\"}");
        return;
    }

    StorageManager& storage = StorageManager::getInstance();
    DeviceConfig cfg;
    cfg.fromJson(storage.readString(StorageManager::PATH_CONFIG));
    cfg.addOrUpdateWifi(ssid, password, true);

    bool ok = storage.atomicWriteString(StorageManager::PATH_CONFIG, cfg.toJson());
    if (ok) {
        DirectRssEngine::getInstance().setDeviceConfig(cfg);
        SyncEngine::getInstance().setConfig(cfg);
        _server.send(200, "application/json", "{\"status\":\"ok\"}");
    } else {
        _server.send(500, "application/json", "{\"status\":\"error\",\"msg\":\"Save failed\"}");
    }
}

void WebPortal::handleApiWifiDelete() {
    if (!_server.hasArg("plain")) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Missing body\"}");
        return;
    }
    JsonDocument doc;
    if (deserializeJson(doc, _server.arg("plain"))) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Invalid JSON\"}");
        return;
    }
    String ssid = doc["ssid"] | "";
    if (ssid.length() == 0) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"SSID required\"}");
        return;
    }

    StorageManager& storage = StorageManager::getInstance();
    DeviceConfig cfg;
    cfg.fromJson(storage.readString(StorageManager::PATH_CONFIG));
    cfg.removeWifi(ssid);

    bool ok = storage.atomicWriteString(StorageManager::PATH_CONFIG, cfg.toJson());
    if (ok) {
        DirectRssEngine::getInstance().setDeviceConfig(cfg);
        SyncEngine::getInstance().setConfig(cfg);
        _server.send(200, "application/json", "{\"status\":\"ok\"}");
    } else {
        _server.send(500, "application/json", "{\"status\":\"error\",\"msg\":\"Save failed\"}");
    }
}

void WebPortal::handleApiWifiScan() {
    Serial.println("[WebPortal] Scanning WiFi networks...");
    int n = WiFi.scanNetworks(false, true); // Synchronous scan
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();

    for (int i = 0; i < n; i++) {
        String ssid = WiFi.SSID(i);
        if (ssid.length() == 0) continue;
        JsonObject o = arr.add<JsonObject>();
        o["ssid"] = ssid;
        o["rssi"] = WiFi.RSSI(i);
        o["enc"] = (int)WiFi.encryptionType(i);
    }
    WiFi.scanDelete();

    String out;
    serializeJson(doc, out);
    _server.send(200, "application/json", out);
}

// -------------------------------------------------------------
// Books Wireless File Transfer
// -------------------------------------------------------------
void WebPortal::handleApiGetBooks() {
    BookManager::getInstance().scanBooks();
    const auto& books = BookManager::getInstance().getBooks();

    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();

    for (const auto& b : books) {
        JsonObject o = arr.add<JsonObject>();
        o["filename"] = b.filename;
        o["title"] = b.title;
        o["ext"] = (b.format == BOOK_FORMAT_EPUB) ? "epub" : "txt";
        o["size_bytes"] = b.fileSize;

        char buf[32];
        if (b.fileSize >= 1024 * 1024) {
            snprintf(buf, sizeof(buf), "%.2f MB", (float)b.fileSize / (1024.0f * 1024.0f));
        } else {
            snprintf(buf, sizeof(buf), "%.1f KB", (float)b.fileSize / 1024.0f);
        }
        o["size_str"] = String(buf);
    }

    String out;
    serializeJson(doc, out);
    _server.send(200, "application/json", out);
}

void WebPortal::handleApiDeleteBook() {
    if (!_server.hasArg("plain")) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Missing body\"}");
        return;
    }
    JsonDocument req;
    deserializeJson(req, _server.arg("plain"));
    String filename = req["filename"] | "";
    if (filename.length() == 0) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Filename required\"}");
        return;
    }

    if (!filename.startsWith("/")) filename = "/" + filename;
    String fullPath = String(StorageManager::DIR_BOOKS) + filename;

    StorageManager& storage = StorageManager::getInstance();
    bool ok = storage.deleteFile(fullPath);
    BookManager::getInstance().scanBooks();

    if (ok) {
        _server.send(200, "application/json", "{\"status\":\"ok\"}");
    } else {
        _server.send(500, "application/json", "{\"status\":\"error\",\"msg\":\"Delete failed\"}");
    }
}

void WebPortal::handleBookUpload() {
    HTTPUpload& upload = _server.upload();
    if (upload.status == UPLOAD_FILE_START) {
        String filename = upload.filename;
        // Clean filename (strip directory components if browser sent path)
        int slashIdx = filename.lastIndexOf('/');
        if (slashIdx >= 0) filename = filename.substring(slashIdx + 1);
        int backslashIdx = filename.lastIndexOf('\\');
        if (backslashIdx >= 0) filename = filename.substring(backslashIdx + 1);

        if (!filename.startsWith("/")) filename = "/" + filename;
        String fullPath = String(StorageManager::DIR_BOOKS) + filename;
        Serial.printf("[WebPortal] Book Upload Start: %s\n", fullPath.c_str());

        StorageManager& storage = StorageManager::getInstance();
        storage.createDirectoryIfNotExists(StorageManager::DIR_BOOKS);

        _uploadFile = SD.open(fullPath.c_str(), FILE_WRITE);
        if (!_uploadFile) {
            Serial.printf("[WebPortal] Error: Cannot open file for writing: %s\n", fullPath.c_str());
        }
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (_uploadFile) {
            _uploadFile.write(upload.buf, upload.currentSize);
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (_uploadFile) {
            _uploadFile.flush();
            _uploadFile.close();
            Serial.printf("[WebPortal] Book Upload Finished: %u bytes successfully written.\n", upload.totalSize);
            BookManager::getInstance().scanBooks();
        }
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        if (_uploadFile) {
            _uploadFile.close();
            Serial.println("[WebPortal] Book Upload ABORTED by client.");
        }
    }
}

// -------------------------------------------------------------
// Photo Gallery Management API
// -------------------------------------------------------------
void WebPortal::handleApiGetPhotos() {
    StorageManager& storage = StorageManager::getInstance();
    std::vector<String> photos = storage.getPhotoFiles();
    String activePhoto = storage.getActivePhoto();

    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();

    for (const auto& name : photos) {
        JsonObject o = arr.add<JsonObject>();
        o["filename"] = name;
        String fullPath = String(StorageManager::DIR_PHOTOS) + "/" + name;
        size_t sz = storage.getFileSize(fullPath);
        o["size_bytes"] = sz;

        char buf[32];
        if (sz >= 1024 * 1024) {
            snprintf(buf, sizeof(buf), "%.2f MB", (float)sz / (1024.0f * 1024.0f));
        } else {
            snprintf(buf, sizeof(buf), "%.1f KB", (float)sz / 1024.0f);
        }
        o["size_str"] = String(buf);
        o["is_active"] = (name == activePhoto);
    }

    String out;
    serializeJson(doc, out);
    _server.send(200, "application/json", out);
}

void WebPortal::handleApiDeletePhoto() {
    if (!_server.hasArg("plain")) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Missing body\"}");
        return;
    }
    JsonDocument req;
    deserializeJson(req, _server.arg("plain"));
    String filename = req["filename"] | "";
    if (filename.length() == 0) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Filename required\"}");
        return;
    }

    if (!filename.startsWith("/")) filename = "/" + filename;
    String fullPath = String(StorageManager::DIR_PHOTOS) + filename;

    StorageManager& storage = StorageManager::getInstance();
    bool ok = storage.deleteFile(fullPath);

    // If deleted photo was active, clear active photo
    String active = storage.getActivePhoto();
    if (filename.endsWith(active)) {
        storage.setActivePhoto("");
    }

    if (ok) {
        _server.send(200, "application/json", "{\"status\":\"ok\"}");
    } else {
        _server.send(500, "application/json", "{\"status\":\"error\",\"msg\":\"Delete failed\"}");
    }
}

void WebPortal::handleApiSelectPhoto() {
    if (!_server.hasArg("plain")) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Missing body\"}");
        return;
    }
    JsonDocument req;
    deserializeJson(req, _server.arg("plain"));
    String filename = req["filename"] | "";
    if (filename.length() == 0) {
        _server.send(400, "application/json", "{\"status\":\"error\",\"msg\":\"Filename required\"}");
        return;
    }

    int idx = filename.lastIndexOf('/');
    if (idx >= 0) filename = filename.substring(idx + 1);
    idx = filename.lastIndexOf('\\');
    if (idx >= 0) filename = filename.substring(idx + 1);

    StorageManager& storage = StorageManager::getInstance();
    bool ok = storage.setActivePhoto(filename);
    if (ok) {
        _server.send(200, "application/json", "{\"status\":\"ok\"}");
    } else {
        _server.send(500, "application/json", "{\"status\":\"error\",\"msg\":\"Failed to set active photo\"}");
    }
}

void WebPortal::handlePhotoUpload() {
    HTTPUpload& upload = _server.upload();
    if (upload.status == UPLOAD_FILE_START) {
        String filename = upload.filename;
        int slashIdx = filename.lastIndexOf('/');
        if (slashIdx >= 0) filename = filename.substring(slashIdx + 1);
        int backslashIdx = filename.lastIndexOf('\\');
        if (backslashIdx >= 0) filename = filename.substring(backslashIdx + 1);

        if (!filename.startsWith("/")) filename = "/" + filename;
        String fullPath = String(StorageManager::DIR_PHOTOS) + filename;
        Serial.printf("[WebPortal] Photo Upload Start: %s\n", fullPath.c_str());

        StorageManager& storage = StorageManager::getInstance();
        storage.createDirectoryIfNotExists(StorageManager::DIR_PHOTOS);

        _uploadFile = SD.open(fullPath.c_str(), FILE_WRITE);
        if (!_uploadFile) {
            Serial.printf("[WebPortal] Error: Cannot open photo file for writing: %s\n", fullPath.c_str());
        }
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (_uploadFile) {
            _uploadFile.write(upload.buf, upload.currentSize);
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (_uploadFile) {
            _uploadFile.flush();
            _uploadFile.close();
            Serial.printf("[WebPortal] Photo Upload Finished: %u bytes successfully written.\n", upload.totalSize);

            // Auto-select this photo if no active photo is set yet
            StorageManager& storage = StorageManager::getInstance();
            if (storage.getActivePhoto().length() == 0) {
                String cleanName = upload.filename;
                int slashIdx = cleanName.lastIndexOf('/');
                if (slashIdx >= 0) cleanName = cleanName.substring(slashIdx + 1);
                int backslashIdx = cleanName.lastIndexOf('\\');
                if (backslashIdx >= 0) cleanName = cleanName.substring(backslashIdx + 1);
                storage.setActivePhoto(cleanName);
            }
        }
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        if (_uploadFile) {
            _uploadFile.close();
            Serial.println("[WebPortal] Photo Upload ABORTED by client.");
        }
    }
}

// -------------------------------------------------------------
// System & Articles API
// -------------------------------------------------------------
void WebPortal::handleApiGetStatus() {
    StorageManager& storage = StorageManager::getInstance();
    HAL& hal = HAL::getInstance();

    JsonDocument doc;
    doc["sd_total_bytes"] = storage.getTotalBytes();
    doc["sd_used_bytes"] = storage.getUsedBytes();
    BatteryStatus bat = hal.getBatteryStatus();
    doc["battery_mv"] = (int)(bat.voltage * 1000.0f);
    doc["battery_level"] = bat.percentage;

    // Count articles from manifest
    MagazineCatalog catalog;
    storage.loadManifest(catalog);
    doc["article_count"] = catalog.articles.size();
    doc["book_count"] = BookManager::getInstance().getBookCount();

    uint32_t uptimeSec = millis() / 1000;
    char upBuf[32];
    snprintf(upBuf, sizeof(upBuf), "%u分%u秒", (unsigned int)(uptimeSec / 60), (unsigned int)(uptimeSec % 60));
    doc["uptime_str"] = String(upBuf);

    String out;
    serializeJson(doc, out);
    _server.send(200, "application/json", out);
}

void WebPortal::handleApiClearArticles() {
    StorageManager& storage = StorageManager::getInstance();
    Serial.println("[WebPortal] Clearing articles and cached assets...");

    // Remove articles directory files
    File dir = SD.open(StorageManager::DIR_ARTICLES);
    if (dir) {
        File file = dir.openNextFile();
        while (file) {
            String path = String(StorageManager::DIR_ARTICLES) + "/" + file.name();
            file.close();
            SD.remove(path.c_str());
            file = dir.openNextFile();
        }
        dir.close();
    }

    // Remove assets directory files
    File assetDir = SD.open(StorageManager::DIR_ASSETS);
    if (assetDir) {
        File file = assetDir.openNextFile();
        while (file) {
            String path = String(StorageManager::DIR_ASSETS) + "/" + file.name();
            file.close();
            SD.remove(path.c_str());
            file = assetDir.openNextFile();
        }
        assetDir.close();
    }

    // Reset manifest
    storage.deleteFile(StorageManager::PATH_MANIFEST);
    _server.send(200, "application/json", "{\"status\":\"ok\"}");
}
