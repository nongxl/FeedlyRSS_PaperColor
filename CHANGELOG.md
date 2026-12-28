# PaperFeed 变更日志 (CHANGELOG)

本文档记录 PaperFeed 项目各版本与阶段的更新历史。遵循 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.0.0/) 格式。

---

## [1.0.0] - 2026-11-05

### 新增 (Added)
- **嵌入式 Web 管理控制台 (Embedded Admin Web Interface)**：
  - `server/app/api/admin.py`：直观优雅的管理面板，集成到根路径 `/` 与 `/admin`；
  - 提供订阅源总数、阅读队列总预算、待读文章数、设备配对密钥卡片及状态看板；
  - 支持一键在线添加 RSS 订阅源与单源即时抓取更新；
  - 支持直接拖拽或选取 OPML 订阅文件（兼容 Feedly / Inoreader）批量导入；
  - 实时查看当前期刊文章队列预估耗时、池类型（Fresh / Backlog）；
  - 支持已配对设备的查看与 Token 一键注销撤销；
  - 支持一键触发即时同步与排期更新 (`/api/v1/sync/now`)。
- **跨平台一键部署与固件烧录运维脚本**：
  - `scripts/setup_windows.bat`：Windows 下自动检测 Python、创建虚拟环境、安装依赖、校验数据目录并执行全量测试；
  - `scripts/run_server.bat`：Windows 下一键激活虚拟环境并以局域网广播模式启动服务端；
  - `scripts/flash_device.bat`：一键检测连接的 COM 串口，调用 PlatformIO 自动完成 M5Stack PaperColor 固件编译并上传，附带串口监视器启动选项；
  - `scripts/setup_linux.sh` & `scripts/run_server.sh`：Linux / 树莓派 / NAS 部署与运行脚本；
  - `deploy/linux/paperfeed.service`：Linux systemd 长期守护进程服务文件。
- **生产级 Docker 编排加固**：
  - `deploy/docker/Dockerfile`：优化为轻量生产镜像，集成 `curl` 健康检查、多架构构建与目录权限规划；
  - `docker-compose.yml`：在仓库根目录提供标准的 Docker Compose 文件，支持一行命令 `docker compose up -d` 快速交付。
- **自动化持续集成工作流 (GitHub Actions CI)**：
  - `.github/workflows/ci.yml`：配置自动化矩阵测试（Python 3.10, 3.11, 3.12）、PlatformIO ESP32-S3 固件构建校验与 Docker 镜像构建验证。
- **全套项目使用手册与开发者文档**：
  - `README.md`：重构为 v1.0.0 正式发布版，包含完整架构流程图、快速开始、控制台说明与文档导航；
  - `docs/INSTALL.md`：详尽的多平台安装与部署指引；
  - `docs/CONFIGURATION.md`：所有配置段落与参数详解；
  - `docs/TROUBLESHOOTING.md`：硬件、网络、SD 卡与电子纸残影全面排查手册；
  - `docs/CONTRIBUTING.md`：开源代码规范与提交流程。
- **全量测试与固件构建**：
  - 新增 `server/tests/test_admin_interface.py`，服务端自动化测试用例扩充至 38 项，保持 100% 绿灯；
  - M5Stack PaperColor 固件编译 100% 成功（Flash 17.3%, RAM 15.1%）。

---

## [0.10.0-phase9] - 2026-11-05

### 新增 (Added)
- **端到端完整闭环集成测试 (End-to-End Workflow)**：
  - `server/tests/test_end_to_end_reliability.py`：实现覆盖完整 13 步工作流的 E2E 自动化测试（OPML/Feed 创建 $\to$ 文章 Block 化落盘 $\to$ 杂志排期 Curate $\to$ 设备配对 $\to$ Bootstrap 握手 $\to$ 首次全量同步 $\to$ 离线阅读状态记录 $\to$ 再次联网批量上报 $\to$ 冲突仲裁与排期更新 $\to$ 增量清单下载与旧文章安全出队）。
- **故障注入与容灾自愈测试 (Failure Injection)**：
  - **网络中断与 Range 恢复**：测试分片连接断开后，通过 `Range: bytes=X-Y` 进行断点续传恢复（HTTP 206 Partial Content），二进制校验比对完全一致；
  - **传输损坏拦截**：验证位翻转与被篡改的文件无法通过 SHA-256 完整性核验，临时文件被阻断并不予原子转正，确保正式目录永无脏数据；
  - **Token 撤销即时阻断**：设备注销后任何握手与同步请求被 401 彻底拦截，杜绝未授权访问。
- **microSD 缓存老化与空间自动回收 (Cache Management)**：
  - `device/src/StorageManager.cpp`：新增 `cleanupTempFiles` 与 `cleanOldFiles`，在每次同步启动前自动扫描并清除历史意外断电残留的 `.tmp` 垃圾文件；
  - **收藏绝对保护原则**：严禁清理星标收藏文章（`is_saved / is_starred`）与未读文章，仅对已读且未收藏的旧文章进行物理淘汰回收。
- **低功耗与网络生命周期加固 (Battery & Network)**：
  - 同步全流程执行完毕后立即切断 Wi-Fi 射频模块 (`WIFI_OFF`)；离线阅读期间严禁唤醒 RF 无线电；闲置超时自动进入微安级深度休眠。
- **安全防护加固审计 (Security Hardening Review)**：
  - 路径穿越越权下载拦截、日志敏感凭据脱敏以及 API 协议版本兼容性验证通过。
- **测试结果**：
  - 新增 5 项端到端与可靠性核心测试，服务端全套 36 项测试 100% 绿灯通过；固件 PlatformIO 构建 100% 成功。

---

## [0.9.0-phase8] - 2026-11-05

### 新增 (Added)
- **杂志结构体模型与流式反序列化 (ArticleModel)**：
  - `device/include/ArticleModel.h`：建立结构化 Block 数据模型（Heading, Paragraph, Image, Quote, List, Code, HR, ExternalMedia）；实现高效安全的 JSON 解析器，准确映射文章元数据（标题、作者、来源、字数、阅读预估时长）与杂志目录（MagazineCatalog）。
- **智能分页排版引擎 (ReaderLayout)**：
  - `device/include/ReaderLayout.h` & `device/src/ReaderLayout.cpp`：针对 400×600 肖像竖屏实现 CJK 汉字与英文混合折行测算算法；预计算页面高度与元素布局，有效避免标题孤行被无故截断；首次进入文章即完成分页（Pagination）预编译，翻页零计算开销。
- **Spectra 6 电子纸杂志渲染器 (MagazineView)**：
  - `device/include/MagazineView.h` & `device/src/MagazineView.cpp`：
    - **杂志封面 (Cover)**：呈现顶级数字杂志装帧，包含大字号 Header、红色期号标牌、头条引言框、阅读预算总时长统计与电池状态；
    - **目录导航 (TOC)**：每页 4 篇卡片式布局，清晰展示来源 Feed 标签（蓝色）、预计阅读分钟数、已读（绿色）/星标（黄色）状态，支持高对比度焦点选中矩形；
    - **正文阅读 (Reader)**：支持各 Block 专用样式的渲染，包括引用块黄色垂直边框、代码块灰色背景、外链视频多媒体卡片与离线二维码直显；
    - **页眉与页脚**：紧凑显示 Feed 来源、页码 (`P. 1/4`)、自适应阅读进度条与收藏状态。
- **阅读器控制器与状态机 (ReaderController)**：
  - `device/include/ReaderController.h` & `device/src/ReaderController.cpp`：支持 `VIEW_COVER`, `VIEW_TOC`, `VIEW_READER`, `VIEW_SYNCING` 4 种视图状态平滑切换；封装按键翻页与打开操作，自动统计每一页的实际阅读驻留时长；文章读至最后一页自动标记 `READ`；支持一键切换星标收藏并将阅读状态实时推入 `PendingStateManager` 持久化队列。
- **固件构建与服务端兼容性验证**：
  - PlatformIO 联合编译完成，Flash 仅占用 17.3% (1.13MB / 6.55MB)，RAM 占用仅 15.1% (49.4KB / 327KB)。
  - 服务端 31 项全量测试 100% 保持绿灯。

---

## [0.8.0-phase7] - 2026-11-05

### 新增 (Added)
- **硬件抽象层 (Hardware Abstraction Layer - HAL)**：
  - `device/include/HAL.h` & `device/src/HAL.cpp`：基于 M5Unified 与 M5GFX 初始化 M5Stack PaperColor 硬件；集成 `M5PM1` 专用电源芯片驱动与电量/电压监控；封装 Spectra 6 400×600 肖像竖屏绘图与全刷接口；实现硬件 RTC 时钟读写与服务端 ISO 时间校准；提供低功耗定时深度休眠机制。
- **microSD 卡抗断电原子存储管理器 (StorageManager)**：
  - `device/include/StorageManager.h` & `device/src/StorageManager.cpp`：建立标准 8 大目录层级（`/paperfeed/{config,manifest,articles,assets,thumbnails,cache,logs}`）；实现写入 `.tmp` 临时文件与 `atomicRename` 原子替换落盘，彻底防止设备在写入时意外断电或拔卡导致损坏；集成 `mbedtls` 极速硬件/软件 SHA-256 完整性校验与文件尺寸比对。
- **离线阅读状态队列管理器 (PendingStateManager)**：
  - `device/include/PendingStateManager.h` & `device/src/PendingStateManager.cpp`：在本地 `/paperfeed/cache/pending_states.json` 持久化记录用户离线状态变更（阅读进度、已读、星标收藏、阅读累加时长）；提供单调递增过滤，联网时打包为 `BatchStateSyncRequest` 批量提交，提交成功后原子清空。
- **设备端 HTTP REST 客户端 (ApiClient)**：
  - `device/include/ApiClient.h` & `device/src/ApiClient.cpp`：基于 ESP32 WiFiClient 与 HTTPClient，实现 Wi-Fi 连接管理与信号强度检测；提供安全 Token 注入 (`X-Device-Token`) 与 API 版本校验 (`X-API-Version: v1`)；实现配对、Bootstrap 握手、增量清单获取；实现文章正文及 6 色位图流式分块下载、临时缓冲写入与 SHA-256 核验；支持离线批量状态上报与同步完成确认。
- **增量同步状态机与生命周期编排 (SyncEngine)**：
  - `device/include/SyncEngine.h` & `device/src/SyncEngine.cpp`：编排全生命周期同步流程（连接 Wi-Fi $\to$ 配对 $\to$ Bootstrap 握手校准 RTC $\to$ 批量上报离线阅读状态 $\to$ 版本对比 $\to$ 增量拉取缺失文章与媒体 $\to$ 依据 `purge_article_ids` 删除淘汰资源释放 SD 卡空间 $\to$ 原子替换新清单 $\to$ 确认完成 $\to$ 即刻断开 Wi-Fi 射频降功耗）；将网络同步与屏幕渲染彻底解耦。
- **固件主入口 (main.cpp)**：
  - `device/src/main.cpp`：协调启动硬件、挂载 SD 卡、加载配置、显示状态界面、按键检测（BtnA 手动触发同步）与闲置超时深度休眠。
- **PlatformIO 构建验证**：
  - 成功完成 ESP32-S3 Arduino 固件全量链接构建，Flash 占用仅 16.8% (1.10MB / 6.55MB)，RAM 占用仅 15.0% (49KB / 327KB)。
  - 服务端自动化测试套件保持 31 项 100% 绿灯。

---

## [0.7.0-phase6] - 2026-11-05

### 新增 (Added)
- **设备配对与凭证生命周期管理 (Device Pairing & Security)**：
  - `server/app/models/entities.py`：`Device` 实体新增 `pairing_code`、`is_revoked` 与 `current_manifest_version` 字段，完成数据库迁移 `4a38c5b7030e`。
  - `server/app/api/auth.py`：实现 `get_authenticated_device` 依赖注入，校验 `X-Device-Token`，检测 Token 撤销状态并即时阻断返回 401，校验 `X-API-Version` 协议兼容性。
  - `server/app/api/v1/endpoints/device.py`：提供 `POST /api/v1/device/pair`（配对码校验与颁发 32 字节高熵安全 Token）与 `POST /api/v1/device/revoke`（即时废除凭证）。
- **设备握手与 Bootstrap 会话协议 (Handshake & Bootstrap)**：
  - `server/app/services/sync_service.py`：实现 `bootstrap_device`，计算当前队列确定性指纹哈希（Manifest Version），根据设备当前版本比对 `has_incremental_update`，生成防重放的短效 `session_token`，下发服务端时间与 Wi-Fi / 轮询策略。
- **增量清单计算与精确待清理集合 (Incremental Manifest & Purge Diff)**：
  - `GET /api/v1/device/manifest`：支持增量比对。当设备提供 `since_version` 时，自动计算下发新增/变更文章及关联二进制 Assets，同时准确计算已读或淘汰的 `purge_article_ids`，通知客户端 SD 卡释放存储空间。
- **离线阅读状态批量提交与多向冲突仲裁 (Batch Reading States & Conflict Resolution)**：
  - `POST /api/v1/device/reading-state/batch`：支持设备在重新联网时批量上报离线阅读数据；
  - 仲裁规则 1：**阅读进度严格单调递增**，网络抖动或旧请求重试不得覆盖更高进度；
  - 仲裁规则 2：**READ 终态防降级**，已读文章不得被设备回退为未读；
  - 仲裁规则 3：**星标收藏持久保留**，阅读完成出队或被忽略绝不破坏 `is_saved`（`is_starred`）标记；
  - 仲裁规则 4：时区感知时间对比，彻底隔离 offset-naive 与 offset-aware 时间戳。
- **HTTP Range 分片断点下载与路径穿越防护**：
  - `server/app/api/v1/endpoints/assets.py`：完善 `GET /api/v1/assets/{asset_id}` 的 RFC 7233 Range 分片支持，返回 HTTP 206 Partial Content 与精确的 `Content-Range`；严格校验媒体文件路径必须限定在系统配置的 `media_dir` 根目录下，杜绝任意形式的目录穿越与未授权读取。
- **即时刷新全链路管道 (Sync Now Pipeline)**：
  - `POST /api/v1/sync/now`：提供一键即时触发全量流程（抓取 $\to$ 提取 Block $\to$ 抖动量化 $\to$ 队列排期），返回流水线完整统计指标。
- **自动化测试**：
  - `server/tests/test_device_sync.py`：新增 5 个全流程单元与集成测试用例，覆盖配对撤销、增量清单与清理比对、离线批量状态仲裁、断点分片续传与安全防御、Sync Now 触发，全套 31 项测试 100% 绿灯。

---

## [0.6.0-phase5] - 2026-11-04

### 新增 (Added)
- **Spectra 6 专属色彩量化与 Floyd-Steinberg 抖动**：
  - `server/app/services/image_dither.py`：针对 M5Stack PaperColor 的 400×600 Spectra 6 电子纸建立微胶囊校准调色板（黑、白、绿、蓝、红、黄），实现 Floyd-Steinberg 误差扩散算法并进行边缘对比度与清晰度增强。
- **GIF 动图与视频媒体静态预览**：
  - 自动剥离动图冗余帧，提取第 0 帧并转换为高质量静态 6 色位图；视频资源自动生成占位卡片与短链接二维码，绝不违规下载版权视频。
- **内置短链接服务与二维码合成**：
  - `server/app/models/entities.py`：新增 `ShortLink` 表模型（通过迁移 `de25f57b9697` 落地）。
  - `server/app/services/shortlink_service.py`：生成紧凑短码与低密度高容错二维码；
  - `server/app/main.py`：提供 `GET /s/{short_code}` 302 自动重定向至原文，累加访问统计。
- **媒体资源生命周期与去重复用**：
  - `server/app/services/media_service.py`：统一维护 `assets` 资源库，支持通过图片 URL 与 SHA-256 全局去重，多篇文章复用同一资源；图片下载失败不阻断整篇文章，保留优雅占位。
- **媒体 REST API 端点**：
  - `server/app/api/v1/endpoints/assets.py`：提供 `GET /api/v1/assets/{id}`（支持 ETag、304 Not Modified 与 SHA-256 标头），提供 `POST /api/v1/assets/process-article/{id}`。
- **自动化测试**：
  - 新增 4 个媒体处理核心测试用例，覆盖 6 色量化、GIF 静态化、短链接二维码与 REST API，全套 26 个测试全数通过。

---

## [0.5.0-phase4] - 2026-11-04

### 新增 (Added)
- **三大内容池智能分流 (Content Pools)**：
  - `server/app/services/queue_scheduler.py`：基于发布时间精确划分 `Fresh`（48小时内即时内容）、`Backlog`（14天内历史未读储备池）和 `Archive`（历史归档内容），时间窗口参数全外置可配。
- **解耦的阅读状态机 (Reading States)**：
  - `server/app/models/queue_dto.py`：支持 `NEW`, `IN_PROGRESS`, `READ`, `SAVED`, `DISMISSED` 5 种状态，支持百分比进度；实现已读（READ）状态与收藏（SAVED / is_starred）状态彻底解耦，已读文章绝不丢失收藏标记。
- **以阅读时长预算为基准的杂志编排算法**：
  - 弃用传统的“文章篇数”计量，全面采用“预估阅读分钟数”为核心调度单位；默认目标库存 120 分钟（1~2 小时阅读量），当余量低于 45 分钟阈值时自动触发平滑补充。
  - 实现 Fresh 与 Backlog 比例均衡控制（如 6:4 分配），避免新文章无限挤占历史未读。
  - 实现单 Feed 最大篇数限制与公平调度（Fair Scheduling），杜绝高频更新源垄断杂志目录。
- **队列业务层与 REST API**：
  - `server/app/services/queue_service.py`：提供设备默认识别、库存计算、自动/强制补齐与状态流转同步。
  - `server/app/api/v1/endpoints/queue.py`：提供 `GET /api/v1/queue`、`GET /api/v1/queue/inventory`、`POST /api/v1/queue/replenish`、`POST /api/v1/queue/rebalance`、`POST /api/v1/queue/items/{id}/state`。
- **自动化测试**：
  - 新增 4 个深度测试用例，覆盖内容池判定、容量预算与 Feed 防垄断、收藏状态解耦与出队、REST 端点全流程，全套 22 个测试全数通过。

---

## [0.4.0-phase3] - 2026-11-04

### 新增 (Added)
- **结构化内容块模型 (Content Blocks)**：
  - `server/app/models/article_blocks.py`：定义标准化轻量 Block（Paragraph, Heading 1~6, Image, Quote, List, Code, Link, HorizontalRule, ExternalMedia），及包含标题、作者、发布时间、分类、状态、Blocks、字数与 Checksum 的 `NormalizedArticleDTO`。
- **正文提纯与 HTML 噪声过滤**：
  - `server/app/services/article_cleaner.py`：剔除 `script`, `style`, `iframe`, `nav`, `footer`, 广告容器、社交按钮等无关噪声；递归解析 HTML DOM 为有序的结构化 Block。
- **可插拔多级提取管道与访问限制保护**：
  - `server/app/services/article_extractor.py`：实现按优先级抽取（RSS自带全文 $\to$ 网页 Readability $\to$ 站点规则 $\to$ RSS摘要降级）；内置付费墙、登录墙及 HTTP 401/403/402 检测机制，严格遵守工程红线，不越界绕过，标记为 `RESTRICTED` 并优雅降级为摘要。
- **双语阅读时长估算算法**：
  - `server/app/services/reading_calculator.py`：按 CJK 汉字字符与非 CJK 英文词汇分别计算（支持图片浏览时长加成），杜绝仅靠 HTML 字符数估算的偏差。
- **文章独立 JSON 存储与数据库同步**：
  - `server/app/storage/article_storage.py`：将完整正文以原子写入方式持久化至 `data/articles/{id}.json`，支持脱离数据库独立消费；同步在 SQLite `articles` 和 `article_contents` 中更新字数、阅读时长、Checksum 和文件引用。
- **文章处理业务与 API**：
  - `server/app/services/article_service.py`：编排单篇处理、缓存读取与批量待处理文章提纯。
  - `server/app/api/v1/endpoints/articles.py`：提供 `GET /api/v1/articles/{id}`、`POST /api/v1/articles/{id}/extract`、`POST /api/v1/articles/extract-pending` 接口。
- **自动化测试**：
  - 新增 4 个全流程测试用例，覆盖清洗转换、双语阅读耗时、付费墙降级、独立磁盘持久化与 REST API，全套 18 个测试全数通过。

---

## [0.3.0-phase2] - 2026-11-04

### 新增 (Added)
- **OPML 导入与导出**：
  - `server/app/adapters/opml.py`：基于 `defusedxml` 安全解析 Feedly 及标准 OPML 文件，完整保留多层级分类文件夹；支持反向导出为 OPML 2.0 XML。
- **RSS 2.0 / Atom 统一解析与文章去重**：
  - `server/app/adapters/parser.py`：标准化提取 GUID、Canonical URL、发布时间（UTC 时区归一）、作者、正文摘要及媒体 Enclosure 附件；对缺失 GUID 的源采用 `SHA256(url + title)` 生成确定性稳定 GUID。
- **出站代理穿透与条件抓取**：
  - `server/app/adapters/proxy.py`：支持 `direct`、`http`、`socks5` 协议，提供全局默认、域名匹配与单源强制直连策略。
  - `server/app/adapters/fetcher.py`：支持 `ETag` 与 `Last-Modified` 条件请求，精准识别 304 Not Modified 避免冗余计算；实现超时控制与指数退避重试机制。
- **Feed 业务管理与批量编排**：
  - `server/app/services/feed_service.py`：提供 Feed 增删改查、分类管理、单源刷新与基于信号量的并发受控全量刷新，实现抓取失败与异常隔离。
- **后台周期轮询任务**：
  - `server/app/workers/scheduler.py`：基于 APScheduler 驱动后台定时抓取，支持在测试/开发环境安全禁用。
- **RESTful API 端点**：
  - `server/app/api/v1/endpoints/feeds.py`：新增 `/api/v1/feeds` 相关 CRUD、OPML 导入导出及刷新端点。
- **数据库表结构扩展**：
  - 生成并应用迁移 `2c18b16b5a90`，为 Feed 增加 `category`, `is_active`, `last_error`, `refresh_interval_minutes` 字段，为 Article 增加 `summary` 字段。
- **自动化测试**：
  - 新增 6 个深度测试用例，涵盖 RSS/Atom、OPML 导入导出、代理决策、ETag/304、故障隔离与 REST 端点，累计 14 个测试全数通过。

---

## [0.2.0-phase1] - 2026-11-04

### 新增 (Added)
- **服务端核心基础架构**：
  - `server/app/core/config.py`：基于 Pydantic v2 与 PyYAML 实现统一配置解析、环境变量动态注入，以及针对 Secret Key、Token、Proxy Password 的敏感字段脱敏机制。
  - `server/app/core/database.py`：基于 SQLAlchemy 2.0 异步引擎 (aiosqlite) 实现连接池、WAL 模式及外键级联控制。
  - `server/app/models/`：根据 Phase 0 契约建立 8 张核心数据表模型（Feed, Article, ArticleContent, Asset, Device, ReadingQueue, ReadingState, SyncSession）。
  - `server/alembic/`：初始化 Alembic 异步数据迁移环境，生成并应用首版数据库迁移 (`862390d43f5f_initial_schema_migration.py`)。
  - `server/app/core/logger.py`：集成 `SensitiveDataFilter` 过滤日志中的敏感密码与 Token，同时输出到控制台与 `data/logs/server.log`。
  - `server/app/storage/paths.py`：自动维护数据目录（database, articles, assets, thumbnails, temp, logs），提供磁盘健康与余量监控。
  - `server/app/api/middleware.py`：实现统一的全局异常拦截器，输出符合 API.md 规范的错误 JSON。
  - `server/app/api/v1/endpoints/health.py`：提供 `GET /api/v1/health` 及 `GET /api/v1/system/info` 端点。
- **自动化测试套件**：
  - 编写涵盖配置、数据库持久性、健康检查、敏感脱敏等 8 个测试用例，全数通过。

---

## [0.1.0-phase0] - 2026-11-04

### 新增 (Added)
- **工程结构初始化**：建立清晰的 Server、Device、Config、Deploy、Docs、Scripts 顶级目录架构。
- **核心架构规范**：
  - `docs/ARCHITECTURE.md`：定义 10 大核心模块边界、数据流、出站代理穿透架构与系统上下文图。
  - `docs/DATABASE.md`：建立 SQLite 实体关系图（feeds, articles, article_contents, assets, devices, reading_queue, reading_states, sync_sessions）及索引约束规范。
  - `docs/API.md`：设计设备增量同步 REST 接口契约（Bootstrap、Queue、Articles、Assets、State Batch、Complete）。
  - `docs/DEVICE.md`：核实 M5Stack PaperColor 硬件参数，设计 SD 卡原子提交协议与抗断电机制。
  - `docs/DEPLOYMENT.md`：详细阐述跨平台部署方案与 Windows 开发机热点/代理网络拓扑。
  - `docs/ADR.md`：记录 5 项关键架构决策（JSON Blocks 排版、SQLAlchemy 2.0、服务端抖动、版本 Hash 比对、预共享密钥）。
- **配置与环境示例**：
  - `config/config.example.yaml`：全量配置模版（支持外置化代理、队列策略与显示规格）。
  - `config/feeds.example.opml`：示例 RSS 订阅源文件。
  - `server/pyproject.toml`：定义 Python 3.11+ 后端依赖规范。
  - `device/platformio.ini`：定义 ESP32-S3 / M5Unified / M5GFX 固件编译规范。

