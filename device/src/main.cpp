#include <Arduino.h>
#include <algorithm>
#include <time.h>
#include "HAL.h"
#include "Config.h"
#include "StorageManager.h"
#include "PendingStateManager.h"
#include "SyncEngine.h"
#include "DirectRssEngine.h"
#include "ReaderController.h"
#include "BookManager.h"
#include "WebPortal.h"
#include "EpdFastRefreshTest.h"

RTC_DATA_ATTR SavedResumeState g_rtcResumeState = {0};
RTC_DATA_ATTR uint32_t g_lastAutoSyncEpoch = 0;
RTC_DATA_ATTR uint32_t g_lastAutoSyncAttemptEpoch = 0;

static DeviceConfig g_config;
static uint32_t g_lastActivityTime = 0;

static uint32_t getCurrentLocalEpoch() {
    DateTimeInfo rtc = HAL::getInstance().getRTCDateTime();
    if (rtc.valid) {
        struct tm t = {};
        t.tm_year = (int)rtc.year - 1900;
        t.tm_mon = (int)rtc.month - 1;
        t.tm_mday = (int)rtc.day;
        t.tm_hour = (int)rtc.hour;
        t.tm_min = (int)rtc.minute;
        t.tm_sec = (int)rtc.second;
        t.tm_isdst = -1;
        time_t ep = mktime(&t);
        if (ep > 1577836800L) return (uint32_t)ep;
    }
    time_t now = time(nullptr);
    return (now >= 1577836800L) ? (uint32_t)now : 0;
}

static void getAutoSyncScheduleHours(uint8_t perDay, uint8_t startHour, std::vector<int>& outHours) {
    outHours.clear();
    if (perDay == 0) return;
    int sh = startHour % 24;
    if (perDay == 1) {
        outHours.push_back(sh);
    } else if (perDay == 2) {
        outHours.push_back(sh);
        outHours.push_back((sh + 12) % 24);
    } else if (perDay == 3) {
        outHours.push_back(sh);
        outHours.push_back((sh + 6) % 24);
        outHours.push_back((sh + 12) % 24);
    } else {
        // 4 times/day spread across waking hours (e.g. 07:00, 12:00, 17:00, 22:00)
        outHours.push_back(sh);
        outHours.push_back((sh + 5) % 24);
        outHours.push_back((sh + 10) % 24);
        outHours.push_back((sh + 15) % 24);
    }
    std::sort(outHours.begin(), outHours.end());
    outHours.erase(std::unique(outHours.begin(), outHours.end()), outHours.end());
}

static uint32_t calcSecondsUntilNextAutoSync(const DeviceConfig& cfg) {
    if (!cfg.auto_sync_enabled || cfg.auto_sync_per_day == 0 || !cfg.hasConfiguredWifi()) {
        return 0;
    }

    std::vector<int> hours;
    getAutoSyncScheduleHours(cfg.auto_sync_per_day, cfg.auto_sync_start_hour, hours);
    if (hours.empty()) return 0;

    DateTimeInfo rtc = HAL::getInstance().getRTCDateTime();
    if (!rtc.valid) {
        // RTC not synced yet -> fallback to uniform interval
        return 86400UL / cfg.auto_sync_per_day;
    }

    uint32_t nowSecOfDay = (uint32_t)rtc.hour * 3600UL + (uint32_t)rtc.minute * 60UL + (uint32_t)rtc.second;
    uint32_t deltaSec = 0;

    for (int h : hours) {
        uint32_t slotSec = (uint32_t)h * 3600UL;
        if (slotSec > nowSecOfDay + 90UL) {
            deltaSec = slotSec - nowSecOfDay;
            break;
        }
    }

    if (deltaSec == 0) {
        // Next slot is tomorrow's first scheduled hour
        deltaSec = (86400UL - nowSecOfDay) + (uint32_t)hours[0] * 3600UL;
    }

    if (deltaSec < 300UL) deltaSec = 300UL;
    if (deltaSec > 86400UL) deltaSec = 86400UL;
    return deltaSec;
}

static bool isAutoSyncDueNow(const DeviceConfig& cfg) {
    if (!cfg.auto_sync_enabled || cfg.auto_sync_per_day == 0 || !cfg.hasConfiguredWifi()) {
        return false;
    }

    DateTimeInfo rtc = HAL::getInstance().getRTCDateTime();
    if (!rtc.valid) return false;

    uint32_t nowEpoch = getCurrentLocalEpoch();
    if (nowEpoch == 0) return false;

    // Cooldown: do not retry within 50 minutes of a previous attempt
    if (g_lastAutoSyncAttemptEpoch > 0 && nowEpoch >= g_lastAutoSyncAttemptEpoch &&
        (nowEpoch - g_lastAutoSyncAttemptEpoch) < 3000UL) {
        return false;
    }

    std::vector<int> hours;
    getAutoSyncScheduleHours(cfg.auto_sync_per_day, cfg.auto_sync_start_hour, hours);
    uint32_t nowSecOfDay = (uint32_t)rtc.hour * 3600UL + (uint32_t)rtc.minute * 60UL + (uint32_t)rtc.second;
    uint32_t dayStartEpoch = nowEpoch - nowSecOfDay;

    for (int h : hours) {
        uint32_t slotSec = (uint32_t)h * 3600UL;
        if (nowSecOfDay >= slotSec && (nowSecOfDay - slotSec) <= 2700UL) {
            // Within 45-min window after scheduled slot; trigger if not yet synced for this slot
            uint32_t slotEpoch = dayStartEpoch + slotSec;
            if (g_lastAutoSyncEpoch < slotEpoch) {
                return true;
            }
        }
    }
    return false;
}

static bool runSilentAutoSync(bool refreshCoverOnSuccess) {
    HAL& hal = HAL::getInstance();
    BatteryStatus bat = hal.getBatteryStatus();
    if (bat.percentage >= 0 && bat.percentage < 15 && !bat.is_charging) {
        Serial.printf("[AutoSync] Battery too low (%d%%, not charging), skipping silent sync.\n", bat.percentage);
        return false;
    }

    uint32_t startEpoch = getCurrentLocalEpoch();
    if (startEpoch > 0) {
        g_lastAutoSyncAttemptEpoch = startEpoch;
    }

    Serial.println("\n[AutoSync] ==================================================");
    Serial.println("[AutoSync] Silent scheduled background sync started...");
    Serial.flush();

    hal.setHighPerformanceMode(true);
    StorageManager::getInstance().ensureMounted();

    ReaderController& controller = ReaderController::getInstance();
    controller.commitTocDismissals();
    g_config = controller.getConfig();

    bool ok = false;
    if (g_config.sync_mode.equalsIgnoreCase("SERVER_SYNC")) {
        SyncEngine& engine = SyncEngine::getInstance();
        engine.setConfig(g_config);
        ok = engine.runSyncCycle(nullptr, false, true);
    } else {
        DirectRssEngine& directEngine = DirectRssEngine::getInstance();
        directEngine.setDeviceConfig(g_config);
        ok = directEngine.runDirectSyncCycle(nullptr, true);
    }

    if (ok) {
        uint32_t doneEpoch = getCurrentLocalEpoch();
        if (doneEpoch > 0) {
            g_lastAutoSyncEpoch = doneEpoch;
            g_lastAutoSyncAttemptEpoch = doneEpoch;
        }
        controller.reloadCatalog();
        if (refreshCoverOnSuccess) {
            Serial.println("[AutoSync] Silent sync succeeded on Cover -> updating cover silently...");
            MagazineView::getInstance().renderCover(controller.getCatalog(), controller.getFeaturedArticleIndex());
        } else {
            Serial.println("[AutoSync] Silent sync succeeded (display untouched to preserve current reading page).");
        }
    } else {
        Serial.println("[AutoSync] Silent sync failed or Wi-Fi unavailable (staying silent, keeping screen intact).");
    }

    hal.setLedPattern(LED_PATTERN_OFF);
    hal.setHighPerformanceMode(false);
    return ok;
}

void onSyncProgress(SyncStatus status, int current, int total, const String& detail) {
    // Spectra 6 E-Paper takes ~12-15s per hardware refresh.
    // During Wi-Fi sync, screen stays completely static (ZERO redraws); RGB LED signals progress.
    HAL& hal = HAL::getInstance();
    switch (status) {
        case SYNC_CONNECTING_WIFI:
        case SYNC_PAIRING:
        case SYNC_BOOTSTRAPPING:
        case SYNC_UPLOADING_STATES:
        case SYNC_FETCHING_MANIFEST:
        case SYNC_DOWNLOADING_RESOURCES:
            hal.setLedPattern(LED_PATTERN_SYNCING);
            break;
        case SYNC_COMPLETED:
            hal.setLedPattern(LED_PATTERN_SUCCESS);
            break;
        case SYNC_FAILED:
            hal.setLedPattern(LED_PATTERN_ERROR);
            break;
        default:
            break;
    }

    if (total > 0) {
        Serial.printf("[Sync] [%d/%d] %s\n", current, total, detail.c_str());
    } else {
        Serial.printf("[Sync] %s\n", detail.c_str());
    }
    Serial.flush();
}

void triggerManualSync() {
    Serial.println("\n[Main] ==================================================");
    Serial.println("[Main] Sync initiated...");
    Serial.flush();
    HAL& hal = HAL::getInstance();
    hal.setHighPerformanceMode(true);
    // Ensure MicroSD is powered on and mounted before any sync operations
    StorageManager::getInstance().ensureMounted();
    // Immediately engage cyan-blue breathing LED before SD cleanup / Wi-Fi / server handshake
    // so there is zero dark gap after the button press flash.
    hal.setLedPattern(LED_PATTERN_SYNCING);
    ReaderController& controller = ReaderController::getInstance();
    controller.commitTocDismissals();
    g_config = controller.getConfig();
    controller.switchView(VIEW_SYNCING);

    bool ok = false;
    String lastError = "";

    if (g_config.sync_mode.equalsIgnoreCase("SERVER_SYNC")) {
        Serial.println("[Main] Sync mode: LAN SERVER_SYNC (Python backend)");
        Serial.flush();
        SyncEngine& engine = SyncEngine::getInstance();
        engine.setConfig(g_config);
        ok = engine.runSyncCycle(onSyncProgress);
        if (!ok) lastError = engine.getLastError();
    } else {
        Serial.println("[Main] Sync mode: STANDALONE DIRECT_RSS (Direct HTTPS fetch)");
        Serial.flush();
        DirectRssEngine& directEngine = DirectRssEngine::getInstance();
        directEngine.setDeviceConfig(g_config);
        ok = directEngine.runDirectSyncCycle(onSyncProgress, false);
        if (!ok) lastError = directEngine.getLastError();
    }

    if (ok) {
        uint32_t nowEpoch = getCurrentLocalEpoch();
        if (nowEpoch > 0) {
            g_lastAutoSyncEpoch = nowEpoch;
            g_lastAutoSyncAttemptEpoch = nowEpoch;
        }
        Serial.println("[Main] Sync completed successfully. Showing green LED confirmation, then rendering cover...");
        hal.setLedPattern(LED_PATTERN_SUCCESS);
        delay(1200); // Let user clearly see emerald green Sync Success indicator before amber E-Paper refresh
        // Reload manifest written to SD during sync, then switch to cover view
        controller.reloadCatalog();
        controller.switchView(VIEW_COVER);
    } else {
        Serial.printf("[Main] Sync failed: %s\n", lastError.c_str());
        hal.setLedPattern(LED_PATTERN_ERROR);
        hal.showStatusMessage("Sync Error", lastError, "[UP/TOP] Retry Sync   [DOWN] Offline Cover");
    }
    hal.setHighPerformanceMode(false);
    g_lastActivityTime = millis();
}

void setup() {
    Serial.begin(115200);
    delay(40);
    Serial.println("\n==================================================");
    Serial.println("  PaperFeed M5Stack PaperColor [v1.0.0] ");
    Serial.println("==================================================");

    // 1. Initialize HAL (M5Unified, M5PM1, Display, Buttons, RTC, LED)
    HAL& hal = HAL::getInstance();
    hal.init();
    Serial.println("[Main] [1/5] HAL and M5PM1 Power initialized.");

    // 2. Mount microSD Storage
    StorageManager& storage = StorageManager::getInstance();
    bool sdOk = storage.init();
    if (!sdOk) {
        hal.showStatusMessage("Storage Error", "MicroSD Card Not Found", "Please insert a formatted FAT32 microSD card.");
        Serial.println("[Main] Error: MicroSD card mount failed!");
        return;
    }
    Serial.println("[Main] [2/5] MicroSD mounted.");

    // 3. Load or initialize configuration
    String configContent = storage.readString(StorageManager::PATH_CONFIG);
    if (configContent.length() > 0) {
        g_config.fromJson(configContent);
        Serial.println("[Main] [3/5] Configuration loaded from SD card.");
    } else {
        storage.atomicWriteString(StorageManager::PATH_CONFIG, g_config.toJson());
        Serial.println("[Main] [3/5] Default configuration written to SD card.");
    }
    Serial.printf("             Sync Mode : %s\n", g_config.sync_mode.c_str());
    Serial.printf("             Server URL: %s\n", g_config.server_url.c_str());
    Serial.printf("             Wi-Fi SSID: %s\n", g_config.wifi_ssid.c_str());

    // 4. Initialize Offline Reading State Manager
    PendingStateManager::getInstance().init();
    Serial.println("[Main] [4/5] Pending reading states ready.");

    // 5. Initialize Sync Engines (Dual-Track: Standalone Direct RSS & Server Sync)
    SyncEngine::getInstance().init(g_config);
    DirectRssEngine::getInstance().init(g_config);

    // 6. Configure Controller & Check Wakeup Cause for Fast Kindle-Style Resume
    ReaderController& controller = ReaderController::getInstance();
    controller.setConfig(g_config);
    controller.setSyncCallback(triggerManualSync);

    esp_sleep_wakeup_cause_t wakeupCause = esp_sleep_get_wakeup_cause();
    Serial.printf("[Main] Boot wakeup cause: %d\n", (int)wakeupCause);

    // 0. Silent Scheduled Auto-Sync Wakeup Path (Timer wakeup from Deep Sleep)
    //    Fetches new articles while preserving unread ones, without disturbing user's reading page,
    //    then immediately returns to ultra-low-power Deep Sleep until the next scheduled slot.
    if (wakeupCause == ESP_SLEEP_WAKEUP_TIMER) {
        bool wasOnCover = (g_rtcResumeState.magic != 0x50415052 ||
                           g_rtcResumeState.viewType == VIEW_COVER ||
                           g_rtcResumeState.viewType == VIEW_NONE);
        runSilentAutoSync(wasOnCover);
        uint32_t nextSleepSec = calcSecondsUntilNextAutoSync(g_config);
        Serial.printf("[AutoSync] Returning to Deep Sleep (next scheduled wakeup in %u s)...\n",
                      (unsigned)nextSleepSec);
        hal.enterDeepSleep(nextSleepSec);
        return;
    }

    bool resumed = false;

    // 1. Fast Path: If waking from Deep Sleep with valid RTC RAM state, resume directly without full SD catalog/book scans
    if (wakeupCause != ESP_SLEEP_WAKEUP_UNDEFINED && g_rtcResumeState.magic == 0x50415052) {
        if (g_rtcResumeState.viewType == VIEW_BOOK_READER && strlen(g_rtcResumeState.bookFilename) > 0) {
            Serial.printf("[Main] Fast RTC resume: book '%s', chap %d, page %d, offset %u (display kept)...\n",
                          g_rtcResumeState.bookFilename, g_rtcResumeState.bookChapter, g_rtcResumeState.bookPage, (unsigned)g_rtcResumeState.bookOffset);
            resumed = controller.resumeBook(g_rtcResumeState.bookFilename, g_rtcResumeState.bookChapter, g_rtcResumeState.bookPage, g_rtcResumeState.bookOffset, false);
        } else if (g_rtcResumeState.viewType == VIEW_BOOKSHELF) {
            Serial.printf("[Main] Fast RTC resume: bookshelf at %d (display kept)...\n", g_rtcResumeState.bookshelfIndex);
            resumed = controller.resumeBookshelf(g_rtcResumeState.bookshelfIndex, false);
        } else if (g_rtcResumeState.viewType == VIEW_READER && g_rtcResumeState.articleId > 0) {
            controller.reloadCatalog();
            Serial.printf("[Main] Fast RTC resume: article %u, page %d (display kept)...\n",
                          g_rtcResumeState.articleId, g_rtcResumeState.pageIndex);
            resumed = controller.resumeArticle(g_rtcResumeState.articleId, g_rtcResumeState.pageIndex, false);
        } else if (g_rtcResumeState.viewType == VIEW_TOC) {
            controller.reloadCatalog();
            Serial.printf("[Main] Fast RTC resume: TOC at item %d (display kept)...\n", g_rtcResumeState.tocIndex);
            resumed = controller.resumeTOC(g_rtcResumeState.tocIndex, false);
        }
    }

    // 2. Cold Boot / Fallback Path: Preload SD Catalog & Bookshelf, then check SD session file
    if (!resumed) {
        controller.reloadCatalog();
        BookManager::getInstance().init();

        ReadingSession session;
        if (controller.loadReadingSession(session)) {
            bool displayRetained = (wakeupCause != ESP_SLEEP_WAKEUP_UNDEFINED);
            if (session.view == VIEW_BOOK_READER && session.bookFilename.length() > 0) {
                Serial.printf("[Main] Resuming saved book '%s', chap %d, page %d, offset %u (displayRetained=%d)...\n",
                              session.bookFilename.c_str(), session.bookChapter, session.bookPage, (unsigned)session.bookOffset, displayRetained);
                resumed = controller.resumeBook(session.bookFilename, session.bookChapter, session.bookPage, session.bookOffset, !displayRetained);
            } else if (session.view == VIEW_BOOKSHELF) {
                Serial.printf("[Main] Resuming saved Bookshelf (index=%d, displayRetained=%d)...\n",
                              session.bookshelfIndex, displayRetained);
                resumed = controller.resumeBookshelf(session.bookshelfIndex, !displayRetained);
            } else if (session.view == VIEW_READER && session.articleId > 0) {
                Serial.printf("[Main] Resuming saved article %u, page %d (displayRetained=%d)...\n",
                              session.articleId, session.pageIndex, displayRetained);
                resumed = controller.resumeArticle(session.articleId, session.pageIndex, !displayRetained);
            } else if (session.view == VIEW_TOC) {
                Serial.printf("[Main] Resuming saved TOC at item %d (displayRetained=%d)...\n",
                              session.tocIndex, displayRetained);
                resumed = controller.resumeTOC(session.tocIndex, !displayRetained);
            }
        }
    }

    if (!resumed) {
        bool needsInitialSync = (!controller.hasArticles() && g_config.hasConfiguredWifi());

        if (needsInitialSync) {
            Serial.println("[Main] [5/5] No local issue found & Wi-Fi configured -> syncing first...");
            triggerManualSync();
        } else {
            Serial.println("[Main] [5/5] Cold boot: rendering Magazine Cover (atomic full-screen refresh)...");
            controller.init();
        }
    } else {
        // If a wake button event is pending dispatch in loop(), keep cyan-blue breathing LED
        // and 240MHz boost active so there is ZERO dark gap before the page refresh begins!
        if (!hal.hasPendingWakeEvent()) {
            hal.setLedPattern(LED_PATTERN_OFF);
            hal.setHighPerformanceMode(false);
            hal.powerOffEpd();
            StorageManager::getInstance().suspend();
        }
    }

    Serial.println("\n==================================================");
    Serial.println("  PaperFeed Ready! [Button Mapping]");
    Serial.println("  - [TOP  Key (G1)] : Read / Open / Star (or Sync on Cover)");
    Serial.println("  - [UP   Key (G10)]: Manual Wi-Fi Sync / Prev Page / Up");
    Serial.println("  - [DOWN Key (G9)] : Table of Contents / Next Page / Down");
    Serial.println("  - [TOP Held >1.2s]: Trigger Deep Clean (15s Full Waveform)");
    Serial.println("--------------------------------------------------");
    Serial.println("  [当前刷新模式]: PLL 100Hz 极速全彩 (0x30=0x07, ~8.3s，回首页封面/相框自动 0x08 原厂保养)");
    Serial.println("  [实验控制台指令] (输入命令回车):");
    Serial.println("  - fast on/off : 开启 / 关闭秒级截断快刷实验模式");
    Serial.println("  - time <ms>   : 调节秒级截断延时 (如: time 850)");
    Serial.println("  - flips <n>   : 连续快刷多少页自动全刷清黄 (默认 3)");
    Serial.println("  - clean       : 立即执行一次 15s 完整清影刷新");
    Serial.println("  - test        : 运行 3 种刷新模式对比基准测试");
    Serial.println("  - epdtest ... : ED2208 底层 SPI 寄存器提速测试 (base|40|50|suite|<tempHex|off> <pllHex|def>)");
    Serial.println("==================================================\n");

    g_lastActivityTime = millis();
}

static uint32_t s_lastSerialActivityMs = 0;

static void handleSerialCommands() {
    static String cmdBuffer = "";
    while (Serial.available()) {
        s_lastSerialActivityMs = millis();
        char c = (char)Serial.read();
        if (c == '\r' || c == '\n') {
            cmdBuffer.trim();
            if (cmdBuffer.length() > 0) {
                g_lastActivityTime = millis();
                HAL& hal = HAL::getInstance();
                ReaderController& controller = ReaderController::getInstance();

                if (cmdBuffer.equalsIgnoreCase("test") || cmdBuffer.equalsIgnoreCase("bench")) {
                    hal.runRefreshBenchmark();
                    controller.redrawCurrentView(true);
                } else if (cmdBuffer.equalsIgnoreCase("epdtest") || cmdBuffer.equalsIgnoreCase("epdtest suite")) {
                    EpdFastRefreshTest::getInstance().runPllSweepSuite();
                } else if (cmdBuffer.equalsIgnoreCase("epdtest temp")) {
                    EpdFastRefreshTest::getInstance().runTempProbeSuite();
                } else if (cmdBuffer.equalsIgnoreCase("epdtest base")) {
                    EpdFastRefreshTest::getInstance().runSinglePresetTest(0);
                } else if (cmdBuffer.equalsIgnoreCase("epdtest 40")) {
                    EpdFastRefreshTest::getInstance().runCustomTest(true, 0x28, false, 0x08);
                } else if (cmdBuffer.equalsIgnoreCase("epdtest 50")) {
                    EpdFastRefreshTest::getInstance().runCustomTest(true, 0x32, false, 0x08);
                } else if (cmdBuffer.startsWith("epdtest ") || cmdBuffer.startsWith("EPDTEST ")) {
                    // Format: epdtest <tempHex|off> [pllHex|def]
                    // Example: epdtest 32 06  (0xE0=0x02, 0xE5=0x32=50°C, 0x30=0x06)
                    //          epdtest off 3C (0xE0=0x00, 0x30=0x3C)
                    String args = cmdBuffer.substring(8);
                    args.trim();
                    int sp = args.indexOf(' ');
                    String tempTok = (sp >= 0) ? args.substring(0, sp) : args;
                    String pllTok  = (sp >= 0) ? args.substring(sp + 1) : "def";
                    tempTok.trim();
                    pllTok.trim();

                    bool forceTemp = !tempTok.equalsIgnoreCase("off") && !tempTok.equalsIgnoreCase("none");
                    uint8_t tempVal = forceTemp ? (uint8_t)strtoul(tempTok.c_str(), nullptr, 16) : 0x19;

                    bool overridePll = !pllTok.equalsIgnoreCase("def") && !pllTok.equalsIgnoreCase("default") && pllTok.length() > 0;
                    uint8_t pllVal = overridePll ? (uint8_t)strtoul(pllTok.c_str(), nullptr, 16) : 0x08;

                    EpdFastRefreshTest::getInstance().runCustomTest(forceTemp, tempVal, overridePll, pllVal);
                } else if (cmdBuffer.startsWith("time ") || cmdBuffer.startsWith("TIME ")) {
                    uint32_t ms = cmdBuffer.substring(5).toInt();
                    if (ms >= 400 && ms <= 3000) {
                        hal.setTurboTruncateMs(ms);
                        Serial.printf("[Console] Turbo Fast 截断延时已设为: %u ms\n", (unsigned int)ms);
                    } else {
                        Serial.println("[Console] 错误: 请输入 400 ~ 3000 之间的毫秒数，如: time 900");
                    }
                } else if (cmdBuffer.startsWith("flips ") || cmdBuffer.startsWith("FLIPS ")) {
                    uint32_t count = cmdBuffer.substring(6).toInt();
                    if (count >= 1 && count <= 20) {
                        hal.setMaxFastFlips(count);
                        Serial.printf("[Console] 连续快刷阈值已设为: %u 页 (之后自动全刷清黄)\n", (unsigned int)count);
                    } else {
                        Serial.println("[Console] 错误: 请输入 1 ~ 20 之间的数字，如: flips 3");
                    }
                } else if (cmdBuffer.startsWith("settime ") || cmdBuffer.startsWith("SETTIME ")) {
                    // Format: settime YYYY-MM-DDTHH:MM:SS
                    String timeStr = cmdBuffer.substring(8);
                    timeStr.trim();
                    if (timeStr.length() >= 19) {
                        int y = timeStr.substring(0, 4).toInt();
                        int m = timeStr.substring(5, 7).toInt();
                        int d = timeStr.substring(8, 10).toInt();
                        int h = timeStr.substring(11, 13).toInt();
                        int min = timeStr.substring(14, 16).toInt();
                        int s = timeStr.substring(17, 19).toInt();
                        hal.setRTCDateTime(y, m, d, h, min, s);
                        Serial.printf("[Console] RTC 手动设置成功: %04d-%02d-%02d %02d:%02d:%02d\n", y, m, d, h, min, s);
                        controller.redrawCurrentView(false);
                    } else {
                        Serial.println("[Console] 格式错误，请使用: settime 2026-11-11T16:30:00");
                    }
                } else if (cmdBuffer.equalsIgnoreCase("sync") || cmdBuffer.equalsIgnoreCase("update") || cmdBuffer.equalsIgnoreCase("fetch")) {
                    triggerManualSync();
                } else if (cmdBuffer.equalsIgnoreCase("sync force") || cmdBuffer.equalsIgnoreCase("sync -f")) {
                    Serial.println("[Console] 强制清除本地缓存版本号，执行完整全量同步...");
                    SyncEngine::getInstance().forceFullSync();
                    triggerManualSync();
                } else if (cmdBuffer.startsWith("limit ") || cmdBuffer.startsWith("LIMIT ")) {
                    int lim = cmdBuffer.substring(6).toInt();
                    if (lim >= 1 && lim <= 50) {
                        DirectRssEngine::getInstance().setMaxArticlesPerFeed(lim);
                        Serial.printf("[Console] 独立更新每源抓取上限已设为: %d 篇并已保存\n", lim);
                    } else {
                        Serial.println("[Console] 错误: 请输入 1 ~ 50 之间的文章篇数，如: limit 15");
                    }
                } else if (cmdBuffer.equalsIgnoreCase("wifi")) {
                    auto list = g_config.getEffectiveWifiList();
                    Serial.printf("\n[Console] ======= 已保存 Wi-Fi 列表 (%u 个) =======\n", (unsigned)list.size());
                    for (size_t i = 0; i < list.size(); i++) {
                        Serial.printf("  [%u] %s%s\n", (unsigned)(i + 1), list[i].ssid.c_str(), i == 0 ? " (优先)" : "");
                    }
                    Serial.println("===============================================\n");
                } else if (cmdBuffer.equalsIgnoreCase("autosync") || cmdBuffer.startsWith("autosync ") || cmdBuffer.startsWith("AUTOSYNC ")) {
                    if (cmdBuffer.length() > 9) {
                        String args = cmdBuffer.substring(9);
                        args.trim();
                        int sp = args.indexOf(' ');
                        int perDay = (sp >= 0) ? args.substring(0, sp).toInt() : args.toInt();
                        int startH = (sp >= 0) ? args.substring(sp + 1).toInt() : g_config.auto_sync_start_hour;
                        if (perDay >= 0 && perDay <= 4 && startH >= 0 && startH <= 23) {
                            g_config.auto_sync_enabled = (perDay > 0);
                            g_config.auto_sync_per_day = (uint8_t)perDay;
                            g_config.auto_sync_start_hour = (uint8_t)startH;
                            StorageManager::getInstance().atomicWriteString(StorageManager::PATH_CONFIG, g_config.toJson());
                            controller.setConfig(g_config);
                            Serial.printf("[Console] 自动定时更新已设为: %s (每天 %u 次, 首次 %02u:00)\n",
                                          g_config.auto_sync_enabled ? "开启" : "关闭",
                                          g_config.auto_sync_per_day, g_config.auto_sync_start_hour);
                        } else {
                            Serial.println("[Console] 用法: autosync <0-4> [起始小时 0-23], 如: autosync 2 7");
                        }
                    } else {
                        uint32_t nextSec = calcSecondsUntilNextAutoSync(g_config);
                        Serial.printf("[Console] 定时自动更新: %s | 每天 %u 次 | 起始 %02u:00 | 距下次约 %u 分钟\n",
                                      (g_config.auto_sync_enabled && g_config.auto_sync_per_day > 0) ? "开启" : "关闭",
                                      g_config.auto_sync_per_day, g_config.auto_sync_start_hour,
                                      (unsigned)(nextSec / 60));
                    }
                } else if (cmdBuffer.equalsIgnoreCase("mode") || cmdBuffer.equalsIgnoreCase("mode ?")) {
                    Serial.printf("[Console] 当前更新模式: %s\n", g_config.sync_mode.c_str());
                    Serial.println("  - 输入 'mode direct' : 切换为直接 RSS 抓取模式 (Standalone，脱离 Python 服务端)");
                    Serial.println("  - 输入 'mode server' : 切换为局域网服务端同步模式 (Server Sync)");
                } else if (cmdBuffer.equalsIgnoreCase("mode direct")) {
                    g_config.sync_mode = "DIRECT_RSS";
                    StorageManager::getInstance().atomicWriteString(StorageManager::PATH_CONFIG, g_config.toJson());
                    controller.setConfig(g_config);
                    Serial.println("[Console] 模式已切换并保存为: DIRECT_RSS (设备独立原生抓取)");
                } else if (cmdBuffer.equalsIgnoreCase("mode server")) {
                    g_config.sync_mode = "SERVER_SYNC";
                    StorageManager::getInstance().atomicWriteString(StorageManager::PATH_CONFIG, g_config.toJson());
                    controller.setConfig(g_config);
                    SyncEngine::getInstance().forceFullSync();
                    Serial.println("[Console] 模式已切换并保存为: SERVER_SYNC (局域网 Python 服务端)");
                } else if (cmdBuffer.equalsIgnoreCase("feeds")) {
                    DirectRssEngine& directEngine = DirectRssEngine::getInstance();
                    const auto& s = directEngine.getSettings();
                    Serial.println("\n[Console] ======= 本地直连 RSS 订阅源列表 =======");
                    Serial.printf("  配置路径: %s\n", StorageManager::PATH_FEEDS_CONFIG);
                    Serial.printf("  每源文章上限: %d 篇 | 下载插图: %s | 网络超时: %u ms\n",
                                  s.max_articles_per_feed, s.download_images ? "开启" : "关闭", (unsigned)s.http_timeout_ms);
                    for (size_t i = 0; i < s.feeds.size(); i++) {
                        Serial.printf("  [%u] [ID:%u] %-14s -> %s\n",
                                      (unsigned)(i + 1), s.feeds[i].feed_id, s.feeds[i].title.c_str(), s.feeds[i].url.c_str());
                    }
                    Serial.println("================================================\n");
                } else if (cmdBuffer.equalsIgnoreCase("fast on")) {
                    hal.setFastFlipEnabled(true);
                    Serial.println("[Console] 秒级快刷截断已开启 (TURBO_FAST ENABLED)");
                } else if (cmdBuffer.equalsIgnoreCase("fast off")) {
                    hal.setFastFlipEnabled(false);
                    Serial.println("[Console] 秒级快刷截断已关闭，恢复每页 15 秒慢刷 (FULL WAVEFORM ONLY)");
                } else if (cmdBuffer.equalsIgnoreCase("clean")) {
                    Serial.println("[Console] 正在触发 15 秒深度全刷清影...");
                    controller.redrawCurrentView(true);
                } else if (cmdBuffer.equalsIgnoreCase("help") || cmdBuffer.equalsIgnoreCase("?")) {
                    Serial.println("\n[Console] 支持的指令:");
                    Serial.println("  mode [direct|server] : 查询或切换离线直连抓取/局域网服务端同步");
                    Serial.println("  feeds       : 打印本地 feeds.json 订阅源列表及参数");
                    Serial.println("  sync        : 立即连接 Wi-Fi 同步最新文章与校准时间");
                    Serial.println("  test        : 自动化测试官方 quality vs fastest vs 秒级快刷");
                    Serial.println("  epdtest     : ED2208 底层 SPI 提速全套对比 (基准/40°C/50°C/PLL)");
                    Serial.println("  epdtest <base|40|50> : 运行单组预置 SPI 提速测试");
                    Serial.println("  epdtest <tempHex|off> <pllHex|def> : 自定义 0xE5 温度与 0x30 PLL (例: epdtest 32 06)");
                    Serial.println("  time <ms>   : 设置截断耗时 (400~3000ms, 默认 850)");
                    Serial.println("  flips <n>   : 连续快刷阈值 (1~20, 默认 3)");
                    Serial.println("  fast on/off : 开启或关闭秒级截断");
                    Serial.println("  clean       : 立即执行一次 15s 深度全刷清残影");
                    Serial.println("  settime <ISO>: 手动校准 RTC 时间，如: settime 2026-11-11T16:30:00");
                } else {
                    Serial.printf("[Console] 未知指令: '%s', 输入 'help' 查看帮助\n", cmdBuffer.c_str());
                }
                cmdBuffer = "";
            }
        } else {
            cmdBuffer += c;
        }
    }
}

static uint32_t s_lastCoverMinuteTick = 0;

void loop() {
    handleSerialCommands();

    HAL& hal = HAL::getInstance();
    hal.updateButtons();

    ReaderController& controller = ReaderController::getInstance();

    // 0A. WebPortal Mode Handling: pump web/DNS events and stay awake
    if (controller.getCurrentView() == VIEW_WEB_PORTAL) {
        WebPortal::getInstance().handleClient();
        g_lastActivityTime = millis();
        if (hal.isBtnTopClicked() || hal.isBtnTopHeld() || hal.isBtnUpClicked() || hal.isBtnDownClicked()) {
            Serial.println("[Main] Exiting WebPortal view...");
            hal.flashKeyFeedback();
            controller.switchView(VIEW_MENU);
            if (WebPortal::getInstance().shouldTriggerSyncOnExit()) {
                WebPortal::getInstance().clearSyncTrigger();
                Serial.println("[Main] WebPortal requested sync on exit. Triggering sync...");
                triggerManualSync();
            }
            g_lastActivityTime = millis();
            return;
        }
        delay(5);
        return;
    }

    // 0. Update controller state (Universal Debounced Batch Paging across all views)
    bool wasBatchPending = controller.isBusy();
    controller.update();
    if (wasBatchPending && !controller.isBusy()) {
        // Batch screen refresh just finished -> reset post-refresh activity timer
        g_lastActivityTime = millis();
    }

    bool upClicked   = hal.isBtnUpClicked();
    bool upHeld      = hal.isBtnUpHeld();
    bool downClicked = hal.isBtnDownClicked();
    bool downHeld    = hal.isBtnDownHeld();
    bool topClicked  = hal.isBtnTopClicked();
    bool topHeld     = hal.isBtnTopHeld();

    // 1. Long Press Handlers
    if (topHeld) {
        Serial.println("[Main] [Btn TOP / G1] Long Pressed! Returning to Cover Dashboard...");
        hal.setLedPattern(LED_PATTERN_SYNCING);
        hal.flashKeyFeedback();
        controller.onBtnTopHeld();
        if (!controller.isBusy()) {
            hal.setLedPattern(LED_PATTERN_OFF);
            hal.setHighPerformanceMode(false);
            hal.flushKeyBuffer();
        }
        g_lastActivityTime = millis();
        return;
    }

    if (upHeld) {
        Serial.println("[Main] [Btn UP / G10] Long Pressed!");
        hal.setLedPattern(LED_PATTERN_SYNCING);
        hal.flashKeyFeedback();
        controller.onBtnUpHeld();
        if (!controller.isBusy()) {
            hal.setLedPattern(LED_PATTERN_OFF);
            hal.setHighPerformanceMode(false);
            hal.flushKeyBuffer();
        }
        g_lastActivityTime = millis();
        return;
    }

    if (downHeld) {
        Serial.println("[Main] [Btn DOWN / G9] Long Pressed!");
        hal.setLedPattern(LED_PATTERN_SYNCING);
        hal.flashKeyFeedback();
        controller.onBtnDownHeld();
        if (!controller.isBusy()) {
            hal.setLedPattern(LED_PATTERN_OFF);
            hal.setHighPerformanceMode(false);
            hal.flushKeyBuffer();
        }
        g_lastActivityTime = millis();
        return;
    }

    // 2. Click (Short Press) Handlers
    // 单屏盲操菜单(主菜单/设置/实验页)按 UP/DOWN 时直接由 controller 内部提供短闪/边界双闪，
    // 不提前切到 SYNCING 呼吸灯，避免干扰盲操手感与反复拉起呼吸任务
    bool isBlindMenuNav = controller.isMenuBlindView() && (upClicked || downClicked) && !topClicked;
    if ((upClicked || downClicked || topClicked) && !isBlindMenuNav) {
        hal.setLedPattern(LED_PATTERN_SYNCING);
        hal.flashKeyFeedback();
    }

    if (upClicked) {
        Serial.println("[Main] [Btn UP / G10] Clicked!");
        if (controller.getCurrentView() == VIEW_COVER || controller.getCurrentView() == VIEW_SYNCING) {
            triggerManualSync();
            return;
        }
        controller.onBtnUp();
        if (!controller.isBusy()) {
            hal.setLedPattern(LED_PATTERN_OFF);
            hal.setHighPerformanceMode(false);
        }
        g_lastActivityTime = millis();
    } else if (downClicked) {
        Serial.println("[Main] [Btn DOWN / G9] Clicked!");
        if (controller.getCurrentView() == VIEW_SYNCING) {
            controller.switchView(VIEW_COVER);
            g_lastActivityTime = millis();
            return;
        }
        controller.onBtnDown();
        if (!controller.isBusy()) {
            hal.setLedPattern(LED_PATTERN_OFF);
            hal.setHighPerformanceMode(false);
        }
        g_lastActivityTime = millis();
    } else if (topClicked) {
        Serial.println("[Main] [Btn TOP / G1] Clicked!");
        if (controller.getCurrentView() == VIEW_SYNCING) {
            triggerManualSync();
            return;
        }
        if (controller.getCurrentView() == VIEW_COVER) {
            if (controller.hasArticles()) {
                controller.onBtnTop();
                g_lastActivityTime = millis();
            } else {
                triggerManualSync();
                return;
            }
        } else {
            controller.onBtnTop();
            if (!controller.isBusy()) {
                hal.setLedPattern(LED_PATTERN_OFF);
                hal.setHighPerformanceMode(false);
            }
            g_lastActivityTime = millis();
        }
    }

    // 3. Cover Dashboard Low-Power Sleep + Periodic Refresh
    //    - Sleeps in Light Sleep after 15s of inactivity (drastically saves battery while keeping display intact)
    //    - Wakes on button press (< 5ms) OR on timer (10 min daytime, 30 min 00:00..07:00) to refresh clock/env/chart
    if (controller.getCurrentView() == VIEW_COVER) {
        uint32_t now = millis();
        if (s_lastCoverMinuteTick == 0) {
            s_lastCoverMinuteTick = now;
        }

        DateTimeInfo rtc = hal.getRTCDateTime();
        uint32_t coverIntervalSec = (rtc.valid && rtc.hour < 7) ? 1800UL : 600UL;
        uint32_t coverIntervalMs = coverIntervalSec * 1000UL;

        bool serialBusy = (s_lastSerialActivityMs > 0) && ((now - s_lastSerialActivityMs) < 30000UL);
        uint32_t idleMs = now - g_lastActivityTime;

        if (now - s_lastCoverMinuteTick >= coverIntervalMs) {
            s_lastCoverMinuteTick = now;
            if (isAutoSyncDueNow(controller.getConfig())) {
                runSilentAutoSync(false);
            }
            Serial.println("[Main] Cover dashboard periodic tick: updating clock, SHT40 & battery trend...");
            MagazineView::getInstance().renderCover(controller.getCatalog(), controller.getFeaturedArticleIndex());
            hal.flushKeyBuffer();
            g_lastActivityTime = millis();
        } else if (idleMs >= 15000UL && !serialBusy) {
            uint32_t elapsedSec = (now - s_lastCoverMinuteTick) / 1000UL;
            uint32_t remainSec = (coverIntervalSec > elapsedSec) ? (coverIntervalSec - elapsedSec) : 10UL;
            if (remainSec < 10UL) remainSec = 10UL;

            bool wokenByButton = hal.enterLightSleep(remainSec);
            g_lastActivityTime = millis();
            hal.updateButtons();
            if (!wokenByButton) {
                // Timer expired -> run silent scheduled sync if due, then refresh Cover dashboard
                s_lastCoverMinuteTick = millis();
                if (isAutoSyncDueNow(controller.getConfig())) {
                    runSilentAutoSync(false);
                }
                Serial.println("[Main] Cover timer wakeup: updating clock, SHT40 & battery trend...");
                MagazineView::getInstance().renderCover(controller.getCatalog(), controller.getFeaturedArticleIndex());
                hal.flushKeyBuffer();
                g_lastActivityTime = millis();
            }
        }
    } else {
        s_lastCoverMinuteTick = 0;
    }

    // 4. Kindle-Style Tickless Reading & Two-Stage Sleep Management (Reader / Bookshelf / TOC / Menu)
    //    - Enters Light Sleep 1.2s after refresh completes (0mA EPD, 0mA SD, ~1.5mA CPU, <5ms button wake)
    //    - Stage 1A: While reading, SD card stays OFF during page flips; flushes progress to SD after 60s idle
    //    - Stage 1B: Remains in instant-wake Light Sleep up to 30 mins (1800s)
    //    - Stage 2 : Transitions to timerless Deep Sleep (0s timer, EXT1 button wake with action pass-through)
    //    - NOTE: Stay awake during ED2208 SPI Lab (VIEW_EPD_TEST / VIEW_EPD_TEST_RESULT) so ESP32-S3 USB CDC
    //      serial monitor never disconnects between consecutive benchmark runs!
    ViewState curView = controller.getCurrentView();
    bool keepAwakeForLab = (curView == VIEW_EPD_TEST || curView == VIEW_EPD_TEST_RESULT);
    if (curView != VIEW_COVER && !keepAwakeForLab && !controller.isBusy()) {
        uint32_t now = millis();
        bool serialBusy = (s_lastSerialActivityMs > 0) && ((now - s_lastSerialActivityMs) < 30000UL);
        uint32_t idleMs = now - g_lastActivityTime;
        // 在单屏盲操菜单(主菜单/设置/实验页)中保持 15s 清醒，确保连续/间隔盲操零休眠唤醒延迟
        uint32_t lightSleepIdleThresholdMs = controller.isMenuBlindView() ? 15000UL : 1200UL;

        if (idleMs >= lightSleepIdleThresholdMs && !serialBusy) {
            const uint32_t deepSleepTimeoutSec = (g_config.idle_sleep_sec >= 300) ? g_config.idle_sleep_sec : 1800UL;
            uint32_t accruedIdleSec = 0;

            // Stage 1A: Fast in-memory reading window (flush dirty progress to SD only after 60s of no page turns)
            if (controller.hasPendingSaves()) {
                Serial.println("[Main] Tickless reading: entering Light Sleep (60s window before SD flush)...");
                bool wokenByButton = hal.enterLightSleep(60);
                if (wokenByButton) {
                    g_lastActivityTime = millis();
                    return; // Immediately dispatch woken button press on next loop() pass!
                }
                // 60s elapsed with no button press -> silently persist reading progress to SD card
                controller.flushPendingSaves();
                StorageManager::getInstance().suspend();
                accruedIdleSec = 60;
            }

            // Stage 1B: Instant-wake RAM standby until deepSleepTimeoutSec (30 mins)
            uint32_t remainSec = (deepSleepTimeoutSec > accruedIdleSec) ? (deepSleepTimeoutSec - accruedIdleSec) : 60UL;
            Serial.printf("[Main] Entering instant-wake Light Sleep (remaining=%u s before Deep Hibernation)...\n", (unsigned)remainSec);
            bool wokenByButton = hal.enterLightSleep(remainSec);
            if (wokenByButton) {
                g_lastActivityTime = millis();
                return; // Immediately dispatch woken button press on next loop() pass!
            }

            // Stage 2: Full inactivity timeout expired -> enter Deep Sleep with scheduled auto-sync timer
            controller.flushPendingSaves();
            controller.syncRtcResumeState();
            g_config = controller.getConfig();
            uint32_t nextSyncSec = calcSecondsUntilNextAutoSync(g_config);
            if (nextSyncSec > 0) {
                Serial.printf("[Main] Inactive >30 mins: entering Deep Sleep (scheduled auto-sync in %u s)...\n",
                              (unsigned)nextSyncSec);
            } else {
                Serial.println("[Main] Inactive >30 mins: entering timerless Deep Sleep (Kindle hibernation)...");
            }
            hal.enterDeepSleep(nextSyncSec);
        }
    }

    delay(20);
}
