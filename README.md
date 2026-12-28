# PaperFeed (数字杂志与电子书阅读系统)

<div align="center">

> **"Server prepares a magazine. PaperColor reads it offline. Bookshelf & Gallery anytime."**  
> （不仅是沉浸式数字日刊，更是多格式电子书架与零功耗桌面艺术相框）

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Python 3.10+](https://img.shields.io/badge/python-3.10+-blue.svg)](https://www.python.org/downloads/)
[![PlatformIO](https://img.shields.io/badge/PlatformIO-ESP32--S3-orange.svg)](https://platformio.org/)
[![FastAPI](https://img.shields.io/badge/FastAPI-1.0.0-green.svg)](https://fastapi.tiangolo.com/)
[![E-Ink](https://img.shields.io/badge/Display-Spectra_6_Color_EPD-purple.svg)](https://m5stack.com)

</div>

---

PaperFeed 是一套专为 **M5Stack PaperColor**（ESP32-S3 + Spectra 6 全彩电子纸）量身打造的高颜值、低功耗数字阅读系统。

不同于传统 RSS 阅读器的红点轰炸与信息焦虑，PaperFeed 秉持 **“断网静享阅读”** 的理念：
- 支持 **Direct RSS 直连模式**（设备直连 Wi-Fi 抓取并解析 RSS，**零服务器门槛**，开箱即用）；
- 支持 **Server Sync 服务端增强模式**（通过自托管服务端进行正文清洗、算法阅读预算排期与 Spectra 6 原生 6 色误差扩散抖动）；
- 集成 **EPUB / TXT 电子书书架**、**无线 Web Portal 手机配网与传书**、**0 功耗电子相册锁屏** 与 **Kindle 级智能深度休眠**。

---

## 🌟 核心特性

### 1. 独立双同步模式 (Direct RSS + Server Sync)
- **Direct RSS 独立引擎**：无需搭建任何 Python 后端服务器，设备直接连接 Wi-Fi 解析 RSS/Atom 源，流式下载正文配图，本地生成排版清单。
- **Server Sync 增强模式**：自建 FastAPI 异步服务端，支持 Trafilatura 正文提取、广告社交元素清洗、Spectra 6 原生色彩抖动与双向已读/收藏状态同步。

### 2. 多格式电子书书架 (EPUB & TXT Bookshelf)
- 支持从 SD 卡 `/paperfeed/books/` 目录读取并展示多本书籍，流式解压解析 `.epub` (XML/HTML) 与长文本 `.txt`。
- **自动断点记忆**：每次退出、关机或休眠自动记录字偏移量、当前章节与阅读进度百分比，下次开机一键无缝续读。

### 3. 便携无线管理后台 (Embedded Web Portal)
- 首页长按【TOP 键】一键开启设备热点（`PaperFeed-Portal`）与 Captive Portal 强制认证门户。
- 手机/电脑直接连入热点自动弹出管理网页（**100% 嵌入式自包含，无任何外网 CDN 依赖**）：
  - 📰 **RSS 订阅管理**：可视化增删改查订阅源、抓取上限调节、一键即时同步、一键恢复预设源。
  - 📚 **无线传书**：浏览器直接将手机中的 `.epub` / `.txt` 发送到墨水屏，即传即读。
  - 🖼️ **相册壁纸**：上传手机照片并设为当前相框展示封面。
  - ⚙️ **Wi-Fi 配网**：内置周围 Wi-Fi 信号自动扫描与密码配置，轻松切换同步模式。
  - 📊 **设备状态**：实时监控 SD 卡容量、电池电压与电量百分比、运行时间。

### 4. 电子相册模式 (Photo Frame / 0 功耗桌面相框)
- 菜单中选择【电子相册】，设备以 **Spectra 6 全彩 6 色精细渲染波形**（`REFRESH_FULL_COLOR`）展示用户预先上传的照片（推荐 400×600）。
- 刷屏完成后，系统自动通过 PMIC 硬件彻底断开电源。利用墨水屏的双稳态物理特性，**整机 0 功耗永久定格**为桌面艺术摆件。

### 5. Kindle 级低功耗架构与全局盲操防抖 (Universal Blind Batch Paging)
- **全局盲操防抖（600ms Settle Delay）**：全面覆盖 RSS 目录、正文阅读、电子书书架、电子书阅读、系统菜单与设置界面。连续快速按键时即时亮起蓝绿 LED 响应，停顿 600ms 后才一次性刷新墨水屏，彻底杜绝墨水屏频繁闪烁。
- **Kindle 式智能待机**：阅读界面闲置超时自动进入微安级无定时器 Deep Sleep，按任意键硬件中断秒级唤醒并恢复阅读进度。
- **首页动态气象钟**：封面保留实时 RTC 时钟、温湿度传感器（SHT30）数据动态刷新。

---

## 🏗️ 系统架构图

```mermaid
flowchart TD
    subgraph Input ["📥 资讯与书籍来源"]
        RSS["公网 RSS / Atom 源"]
        EpubFiles["本地 EPUB / TXT 电子书"]
        Photos["自定义相片 (PNG / JPG / BMP)"]
    end

    subgraph Modes ["⚙️ 双运行架构"]
        DirectEngine["【模式 A】Direct RSS 直连引擎\n(设备端流式拉取 + 离线轻量排版)"]
        ServerEngine["【模式 B】PaperFeed 自建服务端\n(FastAPI + 6色Floyd-Steinberg抖动 + 阅读预算)"]
    end

    subgraph Device ["📱 M5Stack PaperColor 硬件生态"]
        WebPortal["嵌入式 Web Portal (AP 热点配网/传书/相册)"]
        BookshelfEngine["电子书阅读器 (EPUB XML解包 + TXT流式解析)"]
        PhotoFrame["0 功耗电子相册 (Spectra 6 全彩锁屏)"]
        PowerManager["低功耗管理器 (PM1 PMIC + Kindle级休眠 + 盲操防抖)"]
        EPD["Spectra 6 400×600 全彩电子纸显示屏"]
    end

    RSS --> DirectEngine
    RSS --> ServerEngine
    EpubFiles --> WebPortal
    Photos --> WebPortal

    DirectEngine --> PowerManager
    ServerEngine --> PowerManager
    WebPortal --> BookshelfEngine
    WebPortal --> PhotoFrame

    BookshelfEngine --> PowerManager
    PhotoFrame --> EPD
    PowerManager --> EPD
```

---

## 🎮 硬件交互指南

| 按键操作 | 封面首页 (Cover) | 目录 / 书架 (TOC/Bookshelf) | 正文阅读 (Reader) | 功能菜单 (Menu) |
| :--- | :--- | :--- | :--- | :--- |
| **短按 UP** | 向上切换文章摘要 | 向上移动光标 / 上一页 | 向上翻页 | 向上移动选项卡片 |
| **短按 DOWN** | 向下切换文章摘要 | 向下移动光标 / 下一页 | 向下翻页 | 向下移动选项卡片 |
| **短按 TOP** | 进入当前高亮文章 | 进入选中的文章 / 书籍 | 返回上一级目录 | 进入当前功能 |
| **长按 TOP** | **唤出功能主菜单** | 返回封面首页 | 星标收藏 / 返回目录 | 返回封面首页 |
| **短按电源键** | 唤醒设备 / 刷新时钟 | 唤醒设备并恢复阅读 | 唤醒设备并恢复阅读 | 唤醒设备 |
| **双击电源键** | 硬件级切断电源 | 硬件级切断电源 | 硬件级切断电源 | 硬件级切断电源 |

> **RGB LED 状态指示**：
> - **绿蓝呼吸**：正在进行 Wi-Fi 同步、电子书解析、或全屏墨水屏波形渲染；
> - **短促黄/绿闪烁**：按键盲操命中即时反馈；
> - **红色快闪**：翻页触达边界或网络连接异常。

---

## 📂 项目仓库目录

```text
PaperFeed/
├── device/                     # M5Stack PaperColor 固件代码 (PlatformIO)
│   ├── src/                    # 驱动、WebPortal、DirectRSS、EPUB/TXT阅读、低功耗管理
│   ├── include/                # 固件全局头文件与状态机定义
│   └── platformio.ini          # PlatformIO 构建依赖与 ESP32-S3 分区配置
├── server/                     # Python 增强服务端 (可选，FastAPI + SQLite + Pillow)
│   ├── app/                    # 服务端 REST API、色彩量化、阅读队列
│   └── tests/                  # 自动化单元测试与端到端回归套件
├── config/                     # 配置示例模板
│   ├── config.example.yaml     # 服务端完整配置范本
│   └── feeds.example.opml      # 初始推荐订阅源范例
├── deploy/                     # 生产环境 Docker 与 systemd 配置文件
├── scripts/                    # 固件烧录与环境自动化脚本
├── docker-compose.yml          # 服务端 Docker Compose 编排
└── README.md                   # 项目主说明文档
```

---

## ⚡ 极速上手

### 1. 设备固件烧录 (PlatformIO)

1. 准备一张 FAT32 格式的 microSD 卡插入 M5Stack PaperColor 设备；
2. 使用 USB-C 数据线将设备连接至电脑；
3. 执行固件编译与烧录：
   ```bash
   # Windows 自动化烧录脚本
   .\scripts\flash_device.bat

   # 或使用 PlatformIO CLI
   pio run -e m5stack-papercolor -t upload
   ```

### 2. 初始配网与传书 (无需连接电脑)

1. 固件首次开机后，在封面首页**长按 TOP 键**，移动到【无线管理 (Web Portal)】并短按 TOP 进入；
2. 屏幕上将显示热点名称 `PaperFeed-Portal` 与二维码；
3. 用手机 Wi-Fi 连接该热点（免密），浏览器将自动弹出管理后台：
   - 在 **「Wi-Fi 设置」** 扫描并输入家中的 Wi-Fi 密码；
   - 在 **「RSS 订阅」** 添加感兴趣的订阅源，或点击“立即抓取更新”；
   - 在 **「电子书传书」** 直接上传喜欢的 `.epub` 或 `.txt` 小说；
   - 在 **「电子相册」** 上传竖屏壁纸照片。
4. 配置完成后长按 TOP 键返回，即可随时随地静享离线阅读！

---

### 3. 可选：自建 Python 服务端 (Server-Sync 模式)

如果您希望开启云端文章清洗、智能阅读队列与 6 色精细抖动：

```bash
# 复制配置文件模板
cp config/config.example.yaml config/config.yaml

# 通过 Docker Compose 启动服务端
docker compose up -d

# 浏览器访问管理后台
# http://<服务器IP>:8000/admin
```

---

## 🍗 赞赏与支持

如果本项目有帮到你，并且你希望支持本项目继续开源与积极发展，欢迎请我吃顿肯德基！你的每一份支持都是持续打磨体验与更新功能的动力 🙏

<div align="center">
  <table>
    <tr>
      <td align="center">
        <img src="docs/images/donate_wechat.png" alt="微信赞赏码" width="220" /><br />
        <b>微信支付</b>
      </td>
      <td align="center">
        <img src="docs/images/donate_alipay.jpg" alt="支付宝收款码" width="220" /><br />
        <b>支付宝</b>
      </td>
    </tr>
  </table>
</div>

---

## 📄 开源许可证

本项目基于 [MIT License](LICENSE) 开源发布。
欢迎提交 Issue 与 Pull Request 共同改进！
