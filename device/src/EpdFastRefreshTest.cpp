#include "EpdFastRefreshTest.h"
#include "HAL.h"
#include <M5Unified.h>
#include <lgfx/v1/Bus.hpp>
#include <lgfx/v1/panel/Panel_Device.hpp>
#include <lgfx/v1/misc/pixelcopy.hpp>
#include <lgfx/v1/misc/colortype.hpp>
#include <esp_heap_caps.h>
#include <climits>

namespace {

// 与 M5GFX Panel_ED2208.inl 保持完全一致的 Spectra 6 原生 4bpp 调色板
constexpr uint8_t EPD_BLACK  = 0x0;
constexpr uint8_t EPD_WHITE  = 0x1;
constexpr uint8_t EPD_YELLOW = 0x2;
constexpr uint8_t EPD_RED    = 0x3;
constexpr uint8_t EPD_BLUE   = 0x5;
constexpr uint8_t EPD_GREEN  = 0x6;

struct EpdPaletteEntry {
    uint8_t r, g, b, idx;
};

constexpr EpdPaletteEntry kEpdPalette[6] = {
    {   0,   0,   0, EPD_BLACK  },
    { 255, 255, 255, EPD_WHITE  },
    { 255, 243,  56, EPD_YELLOW },
    { 191,   0,   0, EPD_RED    },
    { 100,  64, 255, EPD_BLUE   },
    {  67, 138,  28, EPD_GREEN  },
};

uint8_t mapRgbToEpd4bpp(int32_t r, int32_t g, int32_t b) {
    uint32_t minDist = UINT32_MAX;
    uint8_t best = EPD_WHITE;
    for (size_t i = 0; i < 6; ++i) {
        int32_t dr = r - (int32_t)kEpdPalette[i].r;
        int32_t dg = g - (int32_t)kEpdPalette[i].g;
        int32_t db = b - (int32_t)kEpdPalette[i].b;
        uint32_t dist = (uint32_t)(dr * dr + dg * dg + db * db);
        if (dist < minDist) {
            minDist = dist;
            best = kEpdPalette[i].idx;
        }
    }
    return best;
}

// 单测快捷项 (菜单第 3~6 项，方便单独定格观察当前最优频点 0x07/0x06/0x05 的 6 色画质)
constexpr EpdRegTestConfig kSinglePresets[EpdFastRefreshTest::SINGLE_PRESET_COUNT] = {
    { "Baseline (0x30=0x08 原厂默认)", "原厂基准 0x08", false, false, 0x00, 0x19, false, 0x08 },
    { "PLL 0x07 (7.17s / +50%)",       "单测 PLL 0x07", false, false, 0x00, 0x19, true,  0x07 },
    { "PLL 0x06 (8.42s / +42%)",       "单测 PLL 0x06", false, false, 0x00, 0x19, true,  0x06 },
    { "PLL 0x05 (9.53s / +34%)",       "单测 PLL 0x05", false, false, 0x00, 0x19, true,  0x05 },
};

// 一键 PLL 高位摸顶扫频（共 12 组，纯净关闭温度注入）：
// - 0x07 作为已知最快基准 (7.17s)
// - 0x09 ~ 0x0F 验证 bit3=1 区间是默认开关还是更高倍频
// - 0x17 / 0x27 / 0x37 / 0x77 验证 bits[7:4] 高位在 bit3=0 时能否进一步超频
constexpr EpdRegTestConfig kPllSweepConfigs[EpdFastRefreshTest::PLL_SWEEP_COUNT] = {
    { "PLL 0x07 (已知最快参照 7.17s)", "PLL 0x07", false, false, 0x00, 0x19, true, 0x07 },
    { "PLL 0x09 (bit3=1, 0000_1001)",  "PLL 0x09", false, false, 0x00, 0x19, true, 0x09 },
    { "PLL 0x0A (bit3=1, 0000_1010)",  "PLL 0x0A", false, false, 0x00, 0x19, true, 0x0A },
    { "PLL 0x0B (bit3=1, 0000_1011)",  "PLL 0x0B", false, false, 0x00, 0x19, true, 0x0B },
    { "PLL 0x0C (bit3=1, 0000_1100)",  "PLL 0x0C", false, false, 0x00, 0x19, true, 0x0C },
    { "PLL 0x0D (bit3=1, 0000_1101)",  "PLL 0x0D", false, false, 0x00, 0x19, true, 0x0D },
    { "PLL 0x0E (bit3=1, 0000_1110)",  "PLL 0x0E", false, false, 0x00, 0x19, true, 0x0E },
    { "PLL 0x0F (bit3=1, 0000_1111)",  "PLL 0x0F", false, false, 0x00, 0x19, true, 0x0F },
    { "PLL 0x17 (高位1, 0001_0111)",   "PLL 0x17", false, false, 0x00, 0x19, true, 0x17 },
    { "PLL 0x27 (高位2, 0010_0111)",   "PLL 0x27", false, false, 0x00, 0x19, true, 0x27 },
    { "PLL 0x37 (高位3, 0011_0111)",   "PLL 0x37", false, false, 0x00, 0x19, true, 0x37 },
    { "PLL 0x77 (高位7, 0111_0111)",   "PLL 0x77", false, false, 0x00, 0x19, true, 0x77 },
};

// 一键温度寄存器深度实锤探测（共 5 组）：
// 1. 原生基准
// 2. Pre-0x12 注入 5°C (0x05) -> 验证低温是否会拉长耗时（确认 0xE5 是否真的被芯片读取）
// 3. In-Init (0xAA后、0x00 PSR前) 注入 0°C (0x00) -> 排除初始化时机问题
// 4. In-Init (0xAA后、0x00 PSR前) 注入 50°C (0x32) -> 验证提前注入高温能否提速
// 5. In-Init 60°C (0x3C) + PLL 0x07 -> 验证高温与已知最快 PLL 叠加效果
constexpr EpdRegTestConfig kTempProbeConfigs[EpdFastRefreshTest::TEMP_PROBE_COUNT] = {
    { "Baseline (原生温度, PLL=0x08)",        "基准 (原生温度)",   false, false, 0x00, 0x19, false, 0x08 },
    { "Pre12 5°C (E0=02, E5=05, PLL=08)",     "Pre12 低温 5°C",   true,  false, 0x02, 0x05, false, 0x08 },
    { "InInit 0°C (AA后 E0=02, E5=00)",       "InInit 极寒 0°C",  true,  true,  0x02, 0x00, false, 0x08 },
    { "InInit 50°C (AA后 E0=02, E5=32)",      "InInit 高温 50°C", true,  true,  0x02, 0x32, false, 0x08 },
    { "InInit 60°C + PLL 0x07 (叠加测)",      "60°C + PLL 0x07",  true,  true,  0x02, 0x3C, true,  0x07 },
};

inline void spiWriteCmd(lgfx::IBus* bus, uint8_t cmd) {
    bus->writeCommand(cmd, 8);
}

inline void spiWriteData(lgfx::IBus* bus, uint8_t data) {
    bus->writeData(data, 8);
}

void spiWriteCmdBytes(lgfx::IBus* bus, uint8_t cmd, const uint8_t* data, size_t len) {
    spiWriteCmd(bus, cmd);
    for (size_t i = 0; i < len; ++i) {
        spiWriteData(bus, data[i]);
    }
}

// 高精度等待 BUSY (GPIO 11, 低电平有效: LOW=忙, HIGH=释放)
bool waitBusyHighExact(int16_t pinBusy, uint32_t timeoutMs, uint32_t& outElapsedMs) {
    uint32_t start = millis();
    if (pinBusy < 0) {
        outElapsedMs = 0;
        return true;
    }
    while (digitalRead(pinBusy) == LOW) {
        uint32_t elapsed = millis() - start;
        if (elapsed >= timeoutMs) {
            outElapsedMs = elapsed;
            return false;
        }
        delay(1);
    }
    outElapsedMs = millis() - start;
    return true;
}

// 硬件硬复位 ED2208（GPIO 12）并执行标准 _init_sequence
void resetAndReinitEd2208() {
    pinMode(12, OUTPUT);
    digitalWrite(12, LOW);
    delay(15);
    digitalWrite(12, HIGH);
    delay(35);
    M5.Display.wakeup();
}

// 硬件硬复位后手动执行完整 Panel_ED2208 初始化序列，
// 并在 0xAA (CMDH) 解锁之后、0x00 (PSR) 之前提前注入 0xE0/0xE5，以彻底排查初始化锁存时机
void resetAndCustomInitEd2208(lgfx::IBus* bus, int16_t pinCs, int16_t pinBusy,
                              uint16_t width, uint16_t height,
                              const EpdRegTestConfig& cfg) {
    pinMode(12, OUTPUT);
    digitalWrite(12, LOW);
    delay(15);
    digitalWrite(12, HIGH);
    delay(35);

    uint32_t dummyMs = 0;
    bus->beginTransaction();
    digitalWrite(pinCs, LOW);

    waitBusyHighExact(pinBusy, 5000, dummyMs);
    static constexpr uint8_t cmdAA[] = { 0x49, 0x55, 0x20, 0x08, 0x09, 0x18 };
    spiWriteCmdBytes(bus, 0xAA, cmdAA, sizeof(cmdAA)); // CMDH 解锁

    // 关键验证点：在 0xAA 解锁后、0x00 PSR 之前注入 0xE0/0xE5
    if (cfg.forceTemp) {
        spiWriteCmd(bus, 0xE0);
        spiWriteData(bus, cfg.ccsetVal);
        spiWriteCmd(bus, 0xE5);
        spiWriteData(bus, cfg.fakeTempC);
        Serial.printf("[EpdTest] [SPI] In-Init(0xAA后) 提前注入温度: 0xE0=0x%02X, 0xE5=0x%02X (%u°C)\n",
                      cfg.ccsetVal, cfg.fakeTempC, (unsigned)cfg.fakeTempC);
    }

    static constexpr uint8_t cmd01[] = { 0x3F };
    static constexpr uint8_t cmd00[] = { 0x5F, 0x69 };
    static constexpr uint8_t cmd05[] = { 0x40, 0x1F, 0x1F, 0x2C };
    static constexpr uint8_t cmd08[] = { 0x6F, 0x1F, 0x1F, 0x22 };
    static constexpr uint8_t cmd06[] = { 0x6F, 0x1F, 0x17, 0x17 };
    static constexpr uint8_t cmd03[] = { 0x03, 0x54, 0x00, 0x44 };
    static constexpr uint8_t cmd60[] = { 0x02, 0x00 };
    uint8_t cmd30[] = { cfg.overridePll ? cfg.pllValue : (uint8_t)0x08 };
    static constexpr uint8_t cmd50[] = { 0x3F };
    static constexpr uint8_t cmdE3[] = { 0x2F };
    static constexpr uint8_t cmd84[] = { 0x01 };

    spiWriteCmdBytes(bus, 0x01, cmd01, sizeof(cmd01));
    spiWriteCmdBytes(bus, 0x00, cmd00, sizeof(cmd00));
    spiWriteCmdBytes(bus, 0x05, cmd05, sizeof(cmd05));
    spiWriteCmdBytes(bus, 0x08, cmd08, sizeof(cmd08));
    spiWriteCmdBytes(bus, 0x06, cmd06, sizeof(cmd06));
    spiWriteCmdBytes(bus, 0x03, cmd03, sizeof(cmd03));
    spiWriteCmdBytes(bus, 0x60, cmd60, sizeof(cmd60));
    spiWriteCmdBytes(bus, 0x30, cmd30, sizeof(cmd30));
    spiWriteCmdBytes(bus, 0x50, cmd50, sizeof(cmd50));
    spiWriteCmdBytes(bus, 0xE3, cmdE3, sizeof(cmdE3));
    spiWriteCmdBytes(bus, 0x84, cmd84, sizeof(cmd84));

    waitBusyHighExact(pinBusy, 5000, dummyMs);
    uint8_t cmd61[] = {
        (uint8_t)((width >> 8) & 0xFF),
        (uint8_t)(width & 0xFF),
        (uint8_t)((height >> 8) & 0xFF),
        (uint8_t)(height & 0xFF)
    };
    spiWriteCmdBytes(bus, 0x61, cmd61, sizeof(cmd61));

    bus->wait();
    digitalWrite(pinCs, HIGH);
    bus->endTransaction();
}

} // namespace

EpdFastRefreshTest& EpdFastRefreshTest::getInstance() {
    static EpdFastRefreshTest instance;
    return instance;
}

const EpdRegTestConfig& EpdFastRefreshTest::getSinglePreset(int index) const {
    if (index < 0 || index >= SINGLE_PRESET_COUNT) {
        return kSinglePresets[0];
    }
    return kSinglePresets[index];
}

const EpdRegTestResult& EpdFastRefreshTest::getSingleResult(int index) const {
    static const EpdRegTestResult kEmpty{};
    if (index < 0 || index >= SINGLE_PRESET_COUNT) {
        return kEmpty;
    }
    return _singleResults[index];
}

void EpdFastRefreshTest::drawTestPattern(const EpdRegTestConfig& cfg) {
    M5.Display.setAutoDisplay(false);
    M5.Display.fillScreen(0xFFFFFF);

    // 1. 顶部黑色标题栏
    M5.Display.fillRect(0, 0, 400, 56, 0x000000);
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.setTextSize(1);
    M5.Display.setTextColor(0xFFFFFF, 0x000000);
    M5.Display.drawString("ED2208 寄存器提速靶图", 14, 10);

    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextColor(0xFFFF00, 0x000000);
    M5.Display.drawString(cfg.name, 14, 34);

    // 2. 当前注入寄存器参数卡片
    M5.Display.drawRect(14, 66, 372, 92, 0x000000);
    M5.Display.drawRect(15, 67, 370, 90, 0x000000);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(0x000000, 0xFFFFFF);

    char line1[72];
    if (cfg.forceTemp) {
        snprintf(line1, sizeof(line1), "温度: E0=%02X E5=%02X(%u°C) [%s]",
                 cfg.ccsetVal, cfg.fakeTempC, (unsigned)cfg.fakeTempC,
                 cfg.injectInInit ? "InInit" : "Pre12");
    } else {
        snprintf(line1, sizeof(line1), "温度注入: 关闭 (0xE0=0x00, 使用内置传感器)");
    }

    char line2[64];
    if (cfg.overridePll) {
        snprintf(line2, sizeof(line2), "PLL 帧率: 0x30=0x%02X (覆盖原厂默认 0x08)", cfg.pllValue);
    } else {
        snprintf(line2, sizeof(line2), "PLL 帧率: 0x30=0x08 (原厂默认)");
    }

    M5.Display.drawString(line1, 24, 78);
    M5.Display.drawString(line2, 24, 104);
    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextColor(0x0000FF, 0xFFFFFF);
    M5.Display.drawString("串口实时输出: 0x12 触发 -> BUSY(G11) 释放精确毫秒耗时", 24, 134);

    // 3. Spectra 6 标准六色色块矩阵
    const struct { uint32_t color; const char* label; uint32_t textCol; } swatches[6] = {
        { 0x000000, "黑 BLK", 0xFFFFFF },
        { 0xFFFFFF, "白 WHT", 0x000000 },
        { 0xFF0000, "红 RED", 0xFFFFFF },
        { 0xFFFF00, "黄 YEL", 0x000000 },
        { 0x0000FF, "蓝 BLU", 0xFFFFFF },
        { 0x00AA00, "绿 GRN", 0xFFFFFF },
    };

    const int swW = 118;
    const int swH = 54;
    const int swGapX = 9;
    const int swGapY = 10;
    const int swStartX = 14;
    const int swStartY = 172;

    M5.Display.setFont(&fonts::efontCN_14_b);
    for (int i = 0; i < 6; ++i) {
        int col = i % 3;
        int row = i / 3;
        int x = swStartX + col * (swW + swGapX);
        int y = swStartY + row * (swH + swGapY);
        M5.Display.fillRect(x, y, swW, swH, swatches[i].color);
        M5.Display.drawRect(x, y, swW, swH, 0x000000);
        M5.Display.setTextColor(swatches[i].textCol, swatches[i].color);
        M5.Display.drawCenterString(swatches[i].label, x + swW / 2, y + 18);
    }

    // 4. 黑白阅读清晰度与反白对比测试区
    int textY = 308;
    M5.Display.drawFastHLine(14, textY, 372, 0x000000);
    textY += 10;

    M5.Display.setTextColor(0x000000, 0xFFFFFF);
    M5.Display.setFont(&fonts::efontCN_24_b);
    M5.Display.drawString("墨水屏文字黑度测试 AaBb123", 14, textY);
    textY += 34;

    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.drawString("16pt 粗体：黑白粒子沉降是否饱满无发灰？", 14, textY);
    textY += 26;

    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.drawString("14pt 正文：纸感阅读器日常排版字体清晰度测试。", 14, textY);
    textY += 22;
    M5.Display.drawString("The quick brown fox jumps over the lazy dog 0123456789.", 14, textY);
    textY += 24;

    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.drawString("12pt 小字：观察笔画边缘是否存在残影、泛黄或细线断裂。", 14, textY);
    textY += 24;

    // 5. 高密度黑白细线/反白/串扰测试区
    int gridY = textY;
    for (int x = 14; x < 386; x += 4) {
        M5.Display.drawFastVLine(x, gridY, 26, 0x000000);
    }
    M5.Display.fillRect(14, gridY + 34, 182, 34, 0x000000);
    M5.Display.setFont(&fonts::efontCN_14_b);
    M5.Display.setTextColor(0xFFFFFF, 0x000000);
    M5.Display.drawCenterString("反白黑底锐度测试", 14 + 91, gridY + 43);

    M5.Display.fillRect(204, gridY + 34, 182, 34, 0xFF0000);
    M5.Display.setTextColor(0xFFFF00, 0xFF0000);
    M5.Display.drawCenterString("红底黄字边缘串扰", 204 + 91, gridY + 43);

    // 6. 底部操作提示栏
    M5.Display.fillRect(0, 552, 400, 48, 0x000000);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(0xFFFFFF, 0x000000);
    M5.Display.drawCenterString("观察画质后，按任意键返回实验菜单", 200, 568);
}

void EpdFastRefreshTest::printResultToSerial(const EpdRegTestConfig& cfg, const EpdRegTestResult& res) const {
    Serial.println("\n================ [ED2208 SPI 提速实测] ================");
    Serial.printf("  方案名称           : %s\n", cfg.name);
    if (cfg.forceTemp) {
        Serial.printf("  温度注入 (0xE0/E5) : ON [%s] -> 0xE0=0x%02X, 0xE5=0x%02X (%u°C)\n",
                      cfg.injectInInit ? "In-Init" : "Pre-0x12",
                      cfg.ccsetVal, cfg.fakeTempC, (unsigned)cfg.fakeTempC);
    } else {
        Serial.println("  温度注入 (0xE0/E5) : OFF -> 0xE0=0x00 (原厂内置温度)");
    }
    Serial.printf("  PLL 帧率 (0x30)    : 0x%02X (%s)\n",
                  cfg.overridePll ? cfg.pllValue : 0x08,
                  cfg.overridePll ? "自定义覆盖" : "原厂默认");
    Serial.println("-------------------------------------------------------");
    const char* statusFlag = "";
    if (res.timedOut) statusFlag = " [TIMEOUT!]";
    else if (!res.busyAsserted) statusFlag = " [NO_BUSY_PULSE!]";
    Serial.printf("  [核心] 0x12 -> BUSY释放耗时 : %lu ms (%.2f s)%s\n",
                  (unsigned long)res.refreshBusyMs,
                  res.refreshBusyMs / 1000.0f,
                  statusFlag);
    Serial.printf("  BUSY 拉低响应延迟           : %lu ms (asserted=%d)\n",
                  (unsigned long)res.busyAssertDelayMs, res.busyAsserted ? 1 : 0);
    Serial.printf("  BUSY 低电平纯波形时长       : %lu ms (%.2f s)\n",
                  (unsigned long)res.busyLowDurationMs,
                  res.busyLowDurationMs / 1000.0f);
    Serial.printf("  0x10 SPI 图像传输耗时       : %lu ms\n", (unsigned long)res.transferMs);
    Serial.printf("  0x04 POWER_ON BUSY 耗时     : %lu ms\n", (unsigned long)res.powerOnMs);
    Serial.printf("  0x02 POWER_OFF BUSY 耗时    : %lu ms\n", (unsigned long)res.powerOffMs);
    Serial.printf("  端到端总耗时                : %lu ms (%.2f s)\n",
                  (unsigned long)res.totalMs,
                  res.totalMs / 1000.0f);
    Serial.println("=======================================================\n");
    Serial.flush();
}

EpdRegTestResult EpdFastRefreshTest::runSingleTest(const EpdRegTestConfig& cfg, bool renderTestPattern) {
    EpdRegTestResult res{};
    res.executed = true;

    auto* panel = static_cast<lgfx::Panel_Device*>(M5.Display.getPanel());
    if (!panel) {
        Serial.println("[EpdTest] Error: M5.Display.getPanel() returned nullptr!");
        return res;
    }

    lgfx::IBus* bus = panel->getBus();
    if (!bus) {
        Serial.println("[EpdTest] Error: panel->getBus() returned nullptr!");
        return res;
    }

    const auto& pcfg = panel->config();
    const int16_t pinCs = pcfg.pin_cs;      // M5PaperColor: GPIO 44
    const int16_t pinBusy = pcfg.pin_busy;  // M5PaperColor: GPIO 11
    const uint16_t width = pcfg.panel_width;
    const uint16_t height = pcfg.panel_height;
    const uint32_t rowBytes = (width + 1) >> 1;

    HAL& hal = HAL::getInstance();
    hal.powerOnEpd();
    hal.setHighPerformanceMode(true);
    hal.setLedPattern(LED_PATTERN_REFRESHING);

    pinMode(pinCs, OUTPUT);
    digitalWrite(pinCs, HIGH);
    if (pinBusy >= 0) {
        pinMode(pinBusy, INPUT_PULLUP);
    }

    // 1. 硬件复位并重新初始化 ED2208（支持 In-Init 在 0xAA 解锁后提前注入 0xE0/0xE5）
    if (cfg.injectInInit) {
        resetAndCustomInitEd2208(bus, pinCs, pinBusy, width, height, cfg);
    } else {
        resetAndReinitEd2208();
    }

    // 2. 绘制测试靶图到 PSRAM framebuffer
    if (renderTestPattern) {
        drawTestPattern(cfg);
    }

    auto* rowRgb = static_cast<lgfx::bgr888_t*>(malloc(width * sizeof(lgfx::bgr888_t)));
    auto* row4bpp = static_cast<uint8_t*>(heap_caps_malloc(rowBytes, MALLOC_CAP_DMA | MALLOC_CAP_8BIT));
    if (!row4bpp) {
        row4bpp = static_cast<uint8_t*>(malloc(rowBytes));
    }
    if (!rowRgb || !row4bpp) {
        Serial.println("[EpdTest] Error: Failed to allocate row buffers!");
        if (rowRgb) free(rowRgb);
        if (row4bpp) free(row4bpp);
        hal.setLedPattern(LED_PATTERN_OFF);
        hal.setHighPerformanceMode(false);
        return res;
    }

    Serial.printf("\n[EpdTest] 开始执行: %s (CS=G%d, BUSY=G%d, %ux%u)\n",
                  cfg.name, (int)pinCs, (int)pinBusy, (unsigned)width, (unsigned)height);
    Serial.flush();

    uint32_t tTotalStart = millis();

    // -------------------------------------------------------------------------
    // 阶段 A：通过底层 SPI 发送 0x10 (DTM) 整帧 4bpp 图像数据
    // -------------------------------------------------------------------------
    uint32_t tTransferStart = millis();
    lgfx::pixelcopy_t pc(nullptr, lgfx::bgr888_t::depth, lgfx::bgr888_t::depth);
    pc.no_convert = true;

    bus->beginTransaction();
    digitalWrite(pinCs, LOW);

    spiWriteCmd(bus, 0x10);
    for (uint16_t y = 0; y < height; ++y) {
        panel->readRect(0, y, width, 1, rowRgb, &pc);
        for (uint16_t x = 0; x < width; x += 2) {
            uint8_t c0 = mapRgbToEpd4bpp(rowRgb[x].r, rowRgb[x].g, rowRgb[x].b);
            uint8_t c1 = (x + 1 < width)
                       ? mapRgbToEpd4bpp(rowRgb[x + 1].r, rowRgb[x + 1].g, rowRgb[x + 1].b)
                       : EPD_WHITE;
            row4bpp[x >> 1] = (uint8_t)((c0 << 4) | c1);
        }
        bus->writeBytes(row4bpp, rowBytes, true, false);
    }
    bus->wait();
    digitalWrite(pinCs, HIGH);
    bus->endTransaction();

    res.transferMs = millis() - tTransferStart;
    free(rowRgb);
    free(row4bpp);

    // -------------------------------------------------------------------------
    // 阶段 B：底层 SPI 注入寄存器 + 0x04 -> 0x06 -> 0x12 精确计时 -> 0x02
    // -------------------------------------------------------------------------
    bus->beginTransaction();
    digitalWrite(pinCs, LOW);

    if (cfg.overridePll) {
        spiWriteCmd(bus, 0x30);
        spiWriteData(bus, cfg.pllValue);
        Serial.printf("[EpdTest] [SPI] Pre-0x04 注入 PLL: cmd=0x30 data=0x%02X\n", cfg.pllValue);
    }
    if (cfg.forceTemp) {
        spiWriteCmd(bus, 0xE0);
        spiWriteData(bus, cfg.ccsetVal);
        spiWriteCmd(bus, 0xE5);
        spiWriteData(bus, cfg.fakeTempC);
        Serial.printf("[EpdTest] [SPI] Pre-0x04 注入温度: cmd=0xE0 data=0x%02X, cmd=0xE5 data=0x%02X (%u°C)\n",
                      cfg.ccsetVal, cfg.fakeTempC, (unsigned)cfg.fakeTempC);
    } else {
        spiWriteCmd(bus, 0xE0);
        spiWriteData(bus, 0x00);
    }
    bus->wait();

    // 0x04: POWER_ON
    spiWriteCmd(bus, 0x04);
    bus->wait();
    waitBusyHighExact(pinBusy, 5000, res.powerOnMs);
    delay(200);

    // 0x06: Booster Soft Start（与 Panel_ED2208::_turn_on_display 一致）
    spiWriteCmd(bus, 0x06);
    spiWriteData(bus, 0x6F);
    spiWriteData(bus, 0x1F);
    spiWriteData(bus, 0x17);
    spiWriteData(bus, 0x27);
    bus->wait();
    delay(200);

    // 紧邻 0x12 之前再次确认注入
    if (cfg.overridePll) {
        spiWriteCmd(bus, 0x30);
        spiWriteData(bus, cfg.pllValue);
        Serial.printf("[EpdTest] [SPI] Pre-0x12 注入 PLL: cmd=0x30 data=0x%02X\n", cfg.pllValue);
    }
    if (cfg.forceTemp) {
        spiWriteCmd(bus, 0xE0);
        spiWriteData(bus, cfg.ccsetVal);
        spiWriteCmd(bus, 0xE5);
        spiWriteData(bus, cfg.fakeTempC);
        Serial.printf("[EpdTest] [SPI] Pre-0x12 注入温度: cmd=0xE0 data=0x%02X, cmd=0xE5 data=0x%02X (%u°C)\n",
                      cfg.ccsetVal, cfg.fakeTempC, (unsigned)cfg.fakeTempC);
    } else {
        spiWriteCmd(bus, 0xE0);
        spiWriteData(bus, 0x00);
        Serial.printf("[EpdTest] [SPI] Pre-0x12 基准温度: cmd=0xE0 data=0x00 (PLL=0x%02X)\n",
                      cfg.overridePll ? cfg.pllValue : 0x08);
    }
    bus->wait();
    Serial.flush();

    // -------------------------------------------------------------------------
    // 核心计时点：发送 0x12 (DISPLAY_REFRESH) -> 等待 BUSY 引脚 (GPIO 11) 释放
    // -------------------------------------------------------------------------
    uint32_t tCmd12 = millis();
    spiWriteCmd(bus, 0x12);
    spiWriteData(bus, 0x00);
    bus->wait();

    bool busyAsserted = false;
    uint32_t tBusyAssert = tCmd12;
    if (pinBusy >= 0) {
        while ((millis() - tCmd12) < 1500) {
            if (digitalRead(pinBusy) == LOW) {
                busyAsserted = true;
                tBusyAssert = millis();
                break;
            }
            delay(1);
        }
    }
    res.busyAsserted = busyAsserted;
    res.busyAssertDelayMs = busyAsserted ? (tBusyAssert - tCmd12) : 0;

    uint32_t lowDuration = 0;
    bool released = waitBusyHighExact(pinBusy, 25000, lowDuration);
    uint32_t tBusyRelease = millis();

    res.refreshBusyMs = tBusyRelease - tCmd12;
    res.busyLowDurationMs = busyAsserted ? (tBusyRelease - tBusyAssert) : lowDuration;
    res.timedOut = !released;

    // 0x02: POWER_OFF
    spiWriteCmd(bus, 0x02);
    spiWriteData(bus, 0x00);
    bus->wait();
    waitBusyHighExact(pinBusy, 5000, res.powerOffMs);
    delay(200);

    bus->wait();
    digitalWrite(pinCs, HIGH);
    bus->endTransaction();

    res.totalMs = millis() - tTotalStart;
    res.ok = !res.timedOut;

    // 刷新完成后复位并休眠面板，防止残留实验寄存器
    resetAndReinitEd2208();
    M5.Display.sleep();

    hal.setRgbLed(0, 255, 100, 160);
    delay(100);
    hal.setLedPattern(LED_PATTERN_OFF);
    hal.setHighPerformanceMode(false);
    hal.flushKeyBuffer();

    printResultToSerial(cfg, res);
    return res;
}

EpdRegTestResult EpdFastRefreshTest::runSinglePresetTest(int presetIndex) {
    if (presetIndex < 0 || presetIndex >= SINGLE_PRESET_COUNT) {
        presetIndex = 0;
    }
    EpdRegTestResult res = runSingleTest(kSinglePresets[presetIndex], true);
    _singleResults[presetIndex] = res;
    return res;
}

EpdRegTestResult EpdFastRefreshTest::runCustomTest(bool forceTemp, uint8_t tempVal, bool overridePll, uint8_t pllVal) {
    static char customName[64];
    if (forceTemp && overridePll) {
        snprintf(customName, sizeof(customName), "Custom (E5=0x%02X/%u°C, 30=0x%02X)",
                 tempVal, (unsigned)tempVal, pllVal);
    } else if (forceTemp) {
        snprintf(customName, sizeof(customName), "Custom (E5=0x%02X/%u°C, PLL=Def)",
                 tempVal, (unsigned)tempVal);
    } else if (overridePll) {
        snprintf(customName, sizeof(customName), "Custom (Temp=Off, 30=0x%02X)", pllVal);
    } else {
        snprintf(customName, sizeof(customName), "Custom (Baseline Default)");
    }

    EpdRegTestConfig cfg;
    cfg.name = customName;
    cfg.shortLabel = "自定义 SPI";
    cfg.forceTemp = forceTemp;
    cfg.injectInInit = false;
    cfg.ccsetVal = forceTemp ? 0x02 : 0x00;
    cfg.fakeTempC = tempVal;
    cfg.overridePll = overridePll;
    cfg.pllValue = pllVal;

    return runSingleTest(cfg, true);
}

void EpdFastRefreshTest::runPllSweepSuite() {
    Serial.println("\n#############################################################");
    Serial.println("#  ED2208 方案A: PLL (0x30) 高位摸顶扫频 (0x07,0x09~0x77)   #");
    Serial.println("#   验证 bit3=1 与 bits[7:4] 能否突破 7.17s 进一步超频       #");
    Serial.println("#############################################################");
    Serial.flush();

    for (int i = 0; i < PLL_SWEEP_COUNT; ++i) {
        Serial.printf("\n[PllTopSweep] >>> 进度 [%d/%d]: %s\n", i + 1, PLL_SWEEP_COUNT, kPllSweepConfigs[i].name);
        Serial.flush();
        _pllSweepResults[i] = runSingleTest(kPllSweepConfigs[i], true);

        if (kPllSweepConfigs[i].pllValue == 0x07) {
            _singleResults[1] = _pllSweepResults[i];
        }

        if (i + 1 < PLL_SWEEP_COUNT) {
            Serial.println("[PllTopSweep] 停留 2.0 秒供观察画质...");
            Serial.flush();
            delay(2000);
        }
    }

    // 与已知 0x07 参照以及原厂 0x08 (14417ms) 双重对比
    constexpr uint32_t kOrigBaselineMs = 14417;
    uint32_t ref07Ms = _pllSweepResults[0].refreshBusyMs;

    Serial.println("\n=================== PLL (0x30) 高位摸顶汇总表 ===================");
    Serial.println("| #  | 0x30 值 | 0x12->BUSY(ms) | 对比原厂14.4s | 对比0x07 | 状态 |");
    Serial.println("|----|---------|----------------|---------------|----------|------|");
    for (int i = 0; i < PLL_SWEEP_COUNT; ++i) {
        const auto& cfg = kPllSweepConfigs[i];
        const auto& r = _pllSweepResults[i];
        float vsOrig = (!r.timedOut && r.refreshBusyMs > 0)
                     ? (1.0f - (float)r.refreshBusyMs / (float)kOrigBaselineMs) * 100.0f
                     : 0.0f;
        int32_t diff07 = (int32_t)r.refreshBusyMs - (int32_t)ref07Ms;
        const char* st = r.timedOut ? "TIMEOUT"
                       : (!r.busyAsserted ? "NO_BUSY"
                       : ((i > 0 && r.refreshBusyMs + 200 < ref07Ms) ? "FASTER!" : "OK"));
        Serial.printf("| %2d |  0x%02X   | %10lu ms  | %+11.1f%%  | %+6ldms | %-7s |\n",
                      i + 1,
                      cfg.pllValue,
                      (unsigned long)r.refreshBusyMs,
                      vsOrig,
                      (long)diff07,
                      st);
    }
    Serial.println("=================================================================\n");
    Serial.flush();

    // 在屏幕绘制紧凑清晰的 12 项摸顶汇总表（12 * 38 + 11 * 3 = 489px, y: 54..543）
    HAL& hal = HAL::getInstance();
    hal.beginFrame();
    M5.Display.fillScreen(0xFFFFFF);
    M5.Display.fillRect(0, 0, 400, 46, 0x000000);
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.setTextColor(0xFFFFFF, 0x000000);
    M5.Display.drawString("PLL (0x30) 高位摸顶报告", 14, 14);

    int y = 52;
    const int rowH = 38;
    const int rowGap = 3;
    for (int i = 0; i < PLL_SWEEP_COUNT; ++i) {
        const auto& cfg = kPllSweepConfigs[i];
        const auto& r = _pllSweepResults[i];

        M5.Display.drawRect(14, y, 372, rowH, 0x000000);
        bool fasterThan07 = (i > 0 && !r.timedOut && r.busyAsserted && r.refreshBusyMs + 200 < ref07Ms);
        if (fasterThan07) {
            M5.Display.fillRect(15, y + 1, 6, rowH - 2, 0xFF0000);
        } else if (!r.timedOut && r.busyAsserted && r.refreshBusyMs < 9000) {
            M5.Display.fillRect(15, y + 1, 6, rowH - 2, 0x008800);
        }

        char leftBuf[40];
        snprintf(leftBuf, sizeof(leftBuf), "%2d. 0x30 = 0x%02X%s",
                 i + 1, cfg.pllValue, (i == 0) ? " (参照)" : "");
        M5.Display.setFont(&fonts::efontCN_14_b);
        M5.Display.setTextColor(0x000000, 0xFFFFFF);
        M5.Display.drawString(leftBuf, 28, y + 11);

        char rightBuf[40];
        uint32_t rightCol = 0x000000;
        if (r.timedOut) {
            snprintf(rightBuf, sizeof(rightBuf), "TIMEOUT (>25s)");
            rightCol = 0xFF0000;
        } else if (!r.busyAsserted) {
            snprintf(rightBuf, sizeof(rightBuf), "%lu ms (NO BUSY)", (unsigned long)r.refreshBusyMs);
            rightCol = 0xFF0000;
        } else {
            float vsOrig = (1.0f - (float)r.refreshBusyMs / (float)kOrigBaselineMs) * 100.0f;
            snprintf(rightBuf, sizeof(rightBuf), "%lu ms (%+.0f%%)%s",
                     (unsigned long)r.refreshBusyMs, vsOrig, fasterThan07 ? " *" : "");
            rightCol = fasterThan07 ? 0xFF0000 : ((vsOrig >= 20.0f) ? 0x008800 : 0x0000FF);
        }
        M5.Display.setFont(&fonts::efontCN_14_b);
        M5.Display.setTextColor(rightCol, 0xFFFFFF);
        M5.Display.drawRightString(rightBuf, 376, y + 11);

        y += rowH + rowGap;
    }

    M5.Display.fillRect(0, 552, 400, 48, 0x000000);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(0xFFFFFF, 0x000000);
    M5.Display.drawCenterString("完整明细已输出至串口 | 按任意键返回", 200, 568);

    hal.commitFrame(REFRESH_FULL_COLOR);
}

void EpdFastRefreshTest::runTempProbeSuite() {
    Serial.println("\n#############################################################");
    Serial.println("#  ED2208 方案A: 温度寄存器 (0xE0/0xE5) 深度实锤探测        #");
    Serial.println("#  验证低温变慢 + 0xAA后提前注入时机 + 60°C与PLL0x07叠加    #");
    Serial.println("#############################################################");
    Serial.flush();

    for (int i = 0; i < TEMP_PROBE_COUNT; ++i) {
        Serial.printf("\n[TempDeepProbe] >>> 进度 [%d/%d]: %s\n", i + 1, TEMP_PROBE_COUNT, kTempProbeConfigs[i].name);
        Serial.flush();
        _tempProbeResults[i] = runSingleTest(kTempProbeConfigs[i], true);
        if (i + 1 < TEMP_PROBE_COUNT) {
            delay(1500);
        }
    }

    uint32_t baseMs = _tempProbeResults[0].refreshBusyMs;

    Serial.println("\n================= 0xE0 / 0xE5 深度探测汇总表 =================");
    Serial.println("| # | 方案             | 时机   | 0xE5 | 0x30 | 0x12->BUSY(ms) | 变化   |");
    Serial.println("|---|------------------|--------|------|------|----------------|--------|");
    for (int i = 0; i < TEMP_PROBE_COUNT; ++i) {
        const auto& cfg = kTempProbeConfigs[i];
        const auto& r = _tempProbeResults[i];
        float pct = (baseMs > 0 && r.refreshBusyMs > 0 && !r.timedOut)
                  ? (1.0f - (float)r.refreshBusyMs / (float)baseMs) * 100.0f
                  : 0.0f;
        char e5Str[8];
        if (cfg.forceTemp) snprintf(e5Str, sizeof(e5Str), "0x%02X", cfg.fakeTempC);
        else snprintf(e5Str, sizeof(e5Str), "OFF ");
        Serial.printf("| %d | %-16s | %-6s | %s | 0x%02X | %10lu ms  | %+5.1f%% |\n",
                      i + 1,
                      cfg.shortLabel,
                      cfg.injectInInit ? "InInit" : "Pre12 ",
                      e5Str,
                      cfg.overridePll ? cfg.pllValue : 0x08,
                      (unsigned long)r.refreshBusyMs,
                      pct);
    }
    Serial.println("==============================================================\n");
    Serial.flush();

    HAL& hal = HAL::getInstance();
    hal.beginFrame();
    M5.Display.fillScreen(0xFFFFFF);
    M5.Display.fillRect(0, 0, 400, 48, 0x000000);
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.setTextColor(0xFFFFFF, 0x000000);
    M5.Display.drawString("温度机制与时机实锤探测报告", 14, 15);

    int y = 66;
    for (int i = 0; i < TEMP_PROBE_COUNT; ++i) {
        const auto& cfg = kTempProbeConfigs[i];
        const auto& r = _tempProbeResults[i];

        M5.Display.drawRect(14, y, 372, 78, 0x000000);
        M5.Display.setFont(&fonts::efontCN_14_b);
        M5.Display.setTextColor(0x000000, 0xFFFFFF);
        M5.Display.drawString(String(i + 1) + ". " + cfg.shortLabel, 24, y + 12);

        char regBuf[56];
        if (cfg.forceTemp) {
            snprintf(regBuf, sizeof(regBuf), "[%s] E0=%02X E5=%02X(%u°C) 30=%02X",
                     cfg.injectInInit ? "AA后Init" : "Pre-0x12",
                     cfg.ccsetVal, cfg.fakeTempC, (unsigned)cfg.fakeTempC,
                     cfg.overridePll ? cfg.pllValue : 0x08);
        } else {
            snprintf(regBuf, sizeof(regBuf), "原生温度 (E0=00), 30=08");
        }
        M5.Display.setFont(&fonts::efontCN_12);
        M5.Display.setTextColor(0x555555, 0xFFFFFF);
        M5.Display.drawString(regBuf, 24, y + 40);

        char msBuf[32];
        float pct = (baseMs > 0 && r.refreshBusyMs > 0)
                  ? (1.0f - (float)r.refreshBusyMs / (float)baseMs) * 100.0f
                  : 0.0f;
        if (i == 0) snprintf(msBuf, sizeof(msBuf), "%lu ms (基准)", (unsigned long)r.refreshBusyMs);
        else if (r.timedOut) snprintf(msBuf, sizeof(msBuf), "TIMEOUT");
        else snprintf(msBuf, sizeof(msBuf), "%lu ms (%+.0f%%)", (unsigned long)r.refreshBusyMs, pct);
        M5.Display.setFont(&fonts::efontCN_16_b);
        M5.Display.setTextColor((i == 0) ? 0x000000 : (pct > 5.0f ? 0x008800 : 0x0000FF), 0xFFFFFF);
        M5.Display.drawRightString(msBuf, 374, y + 26);

        y += 90;
    }

    M5.Display.fillRect(0, 552, 400, 48, 0x000000);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(0xFFFFFF, 0x000000);
    M5.Display.drawCenterString("完整明细已输出至串口 | 按任意键返回", 200, 568);

    hal.commitFrame(REFRESH_FULL_COLOR);
}
