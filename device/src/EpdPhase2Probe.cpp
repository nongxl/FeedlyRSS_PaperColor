#include "EpdPhase2Probe.h"
#include "HAL.h"
#include <M5Unified.h>
#include <lgfx/v1/Bus.hpp>
#include <lgfx/v1/panel/Panel_Device.hpp>
#include <lgfx/v1/misc/pixelcopy.hpp>
#include <lgfx/v1/misc/colortype.hpp>
#include <esp_heap_caps.h>
#include <climits>

namespace {

constexpr uint8_t EPD_BLACK = 0x0;
constexpr uint8_t EPD_WHITE = 0x1;

inline void spiCmd(lgfx::IBus* bus, uint8_t cmd) {
    bus->writeCommand(cmd, 8);
}

inline void spiData(lgfx::IBus* bus, uint8_t data) {
    bus->writeData(data, 8);
}

void spiCmdBytes(lgfx::IBus* bus, uint8_t cmd, const uint8_t* data, size_t len) {
    spiCmd(bus, cmd);
    for (size_t i = 0; i < len; ++i) {
        spiData(bus, data[i]);
    }
}

bool waitBusyHigh(int16_t pinBusy, uint32_t timeoutMs, uint32_t& outMs) {
    uint32_t t0 = millis();
    if (pinBusy < 0) {
        outMs = 0;
        return true;
    }
    while (digitalRead(pinBusy) == LOW) {
        uint32_t el = millis() - t0;
        if (el >= timeoutMs) {
            outMs = el;
            return false;
        }
        delay(1);
    }
    outMs = millis() - t0;
    return true;
}

void hwResetEd2208() {
    pinMode(12, OUTPUT);
    digitalWrite(12, LOW);
    delay(15);
    digitalWrite(12, HIGH);
    delay(35);
}

// 3-wire SPI 读取寄存器（发送 cmd -> 切换 beginRead -> 读取 len 字节 -> endRead）
void spiReadReg(lgfx::IBus* bus, int16_t pinCs, int16_t pinBusy,
                uint8_t cmd, uint8_t* outBuf, size_t len, bool waitBusyBeforeRead = false) {
    memset(outBuf, 0, len);
    bus->beginTransaction();
    digitalWrite(pinCs, LOW);

    spiCmd(bus, cmd);
    bus->wait();

    if (waitBusyBeforeRead && pinBusy >= 0) {
        uint32_t dummy = 0;
        delay(5);
        waitBusyHigh(pinBusy, 2000, dummy);
    }

    bus->beginRead();
    bus->readBytes(outBuf, len, false);
    bus->endRead();

    bus->wait();
    digitalWrite(pinCs, HIGH);
    bus->endTransaction();
}

// 执行自定义 PSR (0x00) + PLL (0x30=0x07) 初始化序列
void initEd2208WithCustomPsr(lgfx::IBus* bus, int16_t pinCs, int16_t pinBusy,
                             uint16_t width, uint16_t height,
                             uint8_t psr0, uint8_t psr1, uint8_t pllVal) {
    hwResetEd2208();
    uint32_t dummy = 0;

    bus->beginTransaction();
    digitalWrite(pinCs, LOW);

    waitBusyHigh(pinBusy, 5000, dummy);
    static constexpr uint8_t cmdAA[] = { 0x49, 0x55, 0x20, 0x08, 0x09, 0x18 };
    static constexpr uint8_t cmd01[] = { 0x3F };
    uint8_t cmd00[] = { psr0, psr1 };
    static constexpr uint8_t cmd05[] = { 0x40, 0x1F, 0x1F, 0x2C };
    static constexpr uint8_t cmd08[] = { 0x6F, 0x1F, 0x1F, 0x22 };
    static constexpr uint8_t cmd06[] = { 0x6F, 0x1F, 0x17, 0x17 };
    static constexpr uint8_t cmd03[] = { 0x03, 0x54, 0x00, 0x44 };
    static constexpr uint8_t cmd60[] = { 0x02, 0x00 };
    uint8_t cmd30[] = { pllVal };
    static constexpr uint8_t cmd50[] = { 0x3F };
    static constexpr uint8_t cmdE3[] = { 0x2F };
    static constexpr uint8_t cmd84[] = { 0x01 };

    spiCmdBytes(bus, 0xAA, cmdAA, sizeof(cmdAA));
    spiCmdBytes(bus, 0x01, cmd01, sizeof(cmd01));
    spiCmdBytes(bus, 0x00, cmd00, sizeof(cmd00));
    spiCmdBytes(bus, 0x05, cmd05, sizeof(cmd05));
    spiCmdBytes(bus, 0x08, cmd08, sizeof(cmd08));
    spiCmdBytes(bus, 0x06, cmd06, sizeof(cmd06));
    spiCmdBytes(bus, 0x03, cmd03, sizeof(cmd03));
    spiCmdBytes(bus, 0x60, cmd60, sizeof(cmd60));
    spiCmdBytes(bus, 0x30, cmd30, sizeof(cmd30));
    spiCmdBytes(bus, 0x50, cmd50, sizeof(cmd50));
    spiCmdBytes(bus, 0xE3, cmdE3, sizeof(cmdE3));
    spiCmdBytes(bus, 0x84, cmd84, sizeof(cmd84));

    waitBusyHigh(pinBusy, 5000, dummy);
    uint8_t cmd61[] = {
        (uint8_t)((width >> 8) & 0xFF),
        (uint8_t)(width & 0xFF),
        (uint8_t)((height >> 8) & 0xFF),
        (uint8_t)(height & 0xFF)
    };
    spiCmdBytes(bus, 0x61, cmd61, sizeof(cmd61));

    bus->wait();
    digitalWrite(pinCs, HIGH);
    bus->endTransaction();
}

// 标准 UC8179 / SPD1656 格式 42 字节自定义黑白极速 LUT（严格 DC 平衡，总帧数 120 帧 @ 100Hz ≈ 1.2s）
// 6 字节/段: [4x2bit 电平编码, T1, T2, T3, T4, 重复次数]
// 电平编码: 00=GND(0V), 01=VDH(+正压), 10=VDL(-负压), 11=VDHR
void writeCustomBwLut(lgfx::IBus* bus, int16_t pinCs, bool zeroLut) {
    uint8_t lutC[42]  = {0};
    uint8_t lutWW[42] = {0};
    uint8_t lutKW[42] = {0};
    uint8_t lutWK[42] = {0};
    uint8_t lutKK[42] = {0};
    uint8_t lutBD[42] = {0};

    if (!zeroLut) {
        // 120 帧 = (30 + 30 + 30 + 30) * 1，正负时间严格对称（DC 平衡）：
        // 0x5A = 01_01_10_10 (+, +, -, -), 0xA5 = 10_10_01_01 (-, -, +, +)
        const uint8_t T = 30;
        lutC[0]  = 0x00; lutC[1]  = T; lutC[2]  = T; lutC[3]  = T; lutC[4]  = T; lutC[5]  = 1;
        lutWW[0] = 0x5A; lutWW[1] = T; lutWW[2] = T; lutWW[3] = T; lutWW[4] = T; lutWW[5] = 1;
        lutKW[0] = 0x5A; lutKW[1] = T; lutKW[2] = T; lutKW[3] = T; lutKW[4] = T; lutKW[5] = 1;
        lutWK[0] = 0xA5; lutWK[1] = T; lutWK[2] = T; lutWK[3] = T; lutWK[4] = T; lutWK[5] = 1;
        lutKK[0] = 0xA5; lutKK[1] = T; lutKK[2] = T; lutKK[3] = T; lutKK[4] = T; lutKK[5] = 1;
        lutBD[0] = 0x00; lutBD[1] = T; lutBD[2] = T; lutBD[3] = T; lutBD[4] = T; lutBD[5] = 1;
    }

    bus->beginTransaction();
    digitalWrite(pinCs, LOW);
    spiCmdBytes(bus, 0x20, lutC,  sizeof(lutC));
    spiCmdBytes(bus, 0x21, lutWW, sizeof(lutWW));
    spiCmdBytes(bus, 0x22, lutKW, sizeof(lutKW));
    spiCmdBytes(bus, 0x23, lutWK, sizeof(lutWK));
    spiCmdBytes(bus, 0x24, lutKK, sizeof(lutKK));
    spiCmdBytes(bus, 0x25, lutBD, sizeof(lutBD));
    bus->wait();
    digitalWrite(pinCs, HIGH);
    bus->endTransaction();
}

// 绘制高对比度纯黑白阅读靶图并经 0x10 写入面板显存
void transferBwFramebuffer(lgfx::Panel_Device* panel, lgfx::IBus* bus,
                           int16_t pinCs, uint16_t width, uint16_t height) {
    const uint32_t rowBytes = (width + 1) >> 1;
    auto* rowRgb = static_cast<lgfx::bgr888_t*>(malloc(width * sizeof(lgfx::bgr888_t)));
    auto* row4bpp = static_cast<uint8_t*>(heap_caps_malloc(rowBytes, MALLOC_CAP_DMA | MALLOC_CAP_8BIT));
    if (!row4bpp) row4bpp = static_cast<uint8_t*>(malloc(rowBytes));
    if (!rowRgb || !row4bpp) {
        if (rowRgb) free(rowRgb);
        if (row4bpp) free(row4bpp);
        return;
    }

    lgfx::pixelcopy_t pc(nullptr, lgfx::bgr888_t::depth, lgfx::bgr888_t::depth);
    pc.no_convert = true;

    bus->beginTransaction();
    digitalWrite(pinCs, LOW);
    spiCmd(bus, 0x10);
    for (uint16_t y = 0; y < height; ++y) {
        panel->readRect(0, y, width, 1, rowRgb, &pc);
        for (uint16_t x = 0; x < width; x += 2) {
            uint8_t c0 = ((int)rowRgb[x].r + (int)rowRgb[x].g + (int)rowRgb[x].b) < 384 ? EPD_BLACK : EPD_WHITE;
            uint8_t c1 = EPD_WHITE;
            if (x + 1 < width) {
                c1 = ((int)rowRgb[x + 1].r + (int)rowRgb[x + 1].g + (int)rowRgb[x + 1].b) < 384 ? EPD_BLACK : EPD_WHITE;
            }
            row4bpp[x >> 1] = (uint8_t)((c0 << 4) | c1);
        }
        bus->writeBytes(row4bpp, rowBytes, true, false);
    }
    bus->wait();
    digitalWrite(pinCs, HIGH);
    bus->endTransaction();

    free(rowRgb);
    free(row4bpp);
}

struct ProbeTiming {
    uint32_t powerOnMs;
    uint32_t refreshMs;
    uint32_t powerOffMs;
    bool busyAsserted;
    bool timedOut;
};

ProbeTiming execPowerAndDrf(lgfx::IBus* bus, int16_t pinCs, int16_t pinBusy, uint8_t drfParam) {
    ProbeTiming tm{};
    bus->beginTransaction();
    digitalWrite(pinCs, LOW);

    // 0x04 POWER_ON
    spiCmd(bus, 0x04);
    bus->wait();
    waitBusyHigh(pinBusy, 5000, tm.powerOnMs);
    delay(200);

    // 0x06 Booster Soft Start
    static constexpr uint8_t cmd06[] = { 0x6F, 0x1F, 0x17, 0x27 };
    spiCmdBytes(bus, 0x06, cmd06, sizeof(cmd06));
    bus->wait();
    delay(200);

    // 0x12 DISPLAY_REFRESH + drfParam
    uint32_t t12 = millis();
    spiCmd(bus, 0x12);
    spiData(bus, drfParam);
    bus->wait();

    bool asserted = false;
    if (pinBusy >= 0) {
        while ((millis() - t12) < 1200) {
            if (digitalRead(pinBusy) == LOW) {
                asserted = true;
                break;
            }
            delay(1);
        }
    }
    tm.busyAsserted = asserted;

    uint32_t dummyLow = 0;
    bool ok = waitBusyHigh(pinBusy, 18000, dummyLow);
    tm.refreshMs = millis() - t12;
    tm.timedOut = !ok;

    // 0x02 POWER_OFF
    spiCmd(bus, 0x02);
    spiData(bus, 0x00);
    bus->wait();
    waitBusyHigh(pinBusy, 5000, tm.powerOffMs);
    delay(200);

    bus->wait();
    digitalWrite(pinCs, HIGH);
    bus->endTransaction();
    return tm;
}

void drawBwProbeCard(const char* title, const char* subtitle, bool invertedBand) {
    M5.Display.setAutoDisplay(false);
    M5.Display.fillScreen(0xFFFFFF);
    M5.Display.fillRect(0, 0, 400, 60, 0x000000);
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.setTextColor(0xFFFFFF, 0x000000);
    M5.Display.drawString(title, 16, 10);
    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.drawString(subtitle, 16, 36);

    M5.Display.setTextColor(0x000000, 0xFFFFFF);
    M5.Display.setFont(&fonts::efontCN_24_b);
    M5.Display.drawCenterString("阶段二 黑白 LUT 探针", 200, 100);

    if (invertedBand) {
        M5.Display.fillRect(24, 160, 352, 120, 0x000000);
        M5.Display.setTextColor(0xFFFFFF, 0x000000);
        M5.Display.drawCenterString("BLACK BLOCK TEST", 200, 206);
    } else {
        M5.Display.drawRect(24, 160, 352, 120, 0x000000);
        M5.Display.drawRect(25, 161, 350, 118, 0x000000);
        M5.Display.setTextColor(0x000000, 0xFFFFFF);
        M5.Display.drawCenterString("WHITE BLOCK TEST", 200, 206);
    }

    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.setTextColor(0x000000, 0xFFFFFF);
    M5.Display.drawString("观察是否出现 1~2 秒级黑白刷新：", 24, 320);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.drawString("若耗时骤降至 <2000ms，即证实外部 LUT 可用！", 24, 355);
}

void printHexLine(const char* tag, uint8_t reg, const uint8_t* buf, size_t len) {
    Serial.printf("  %-18s [0x%02X] ->", tag, reg);
    for (size_t i = 0; i < len; ++i) {
        Serial.printf(" %02X", buf[i]);
    }
    Serial.println();
}

} // namespace

EpdPhase2Probe& EpdPhase2Probe::getInstance() {
    static EpdPhase2Probe instance;
    return instance;
}

void EpdPhase2Probe::runSpiAndPsrProbeSuite() {
    auto* panel = static_cast<lgfx::Panel_Device*>(M5.Display.getPanel());
    if (!panel || !panel->getBus()) {
        Serial.println("[Phase2] Error: Panel or SPI bus unavailable!");
        return;
    }
    lgfx::IBus* bus = panel->getBus();
    const auto& pcfg = panel->config();
    const int16_t pinCs = pcfg.pin_cs;
    const int16_t pinBusy = pcfg.pin_busy;
    const uint16_t width = pcfg.panel_width;
    const uint16_t height = pcfg.panel_height;

    HAL& hal = HAL::getInstance();
    hal.powerOnEpd();
    hal.setHighPerformanceMode(true);
    hal.setLedPattern(LED_PATTERN_REFRESHING);

    pinMode(pinCs, OUTPUT);
    digitalWrite(pinCs, HIGH);
    if (pinBusy >= 0) pinMode(pinBusy, INPUT_PULLUP);

    Serial.println("\n#############################################################");
    Serial.println("#   ED2208 阶段二探针套 1: SPI 读ID + PSR 外部LUT 探测      #");
    Serial.println("#############################################################");
    Serial.flush();

    // =========================================================================
    // Part A: 3-wire SPI 只读寄存器探测（验证 3-wire 读通路 + 获取 IC ID/状态/温度）
    // =========================================================================
    initEd2208WithCustomPsr(bus, pinCs, pinBusy, width, height, 0x5F, 0x69, 0x07);
    uint8_t revBuf[4], flgBefore[2], flgAfter[2], tscBuf[2], otpBuf[4], lutReadBuf[8];

    spiReadReg(bus, pinCs, pinBusy, 0x70, revBuf, sizeof(revBuf));
    spiReadReg(bus, pinCs, pinBusy, 0x71, flgBefore, sizeof(flgBefore));
    spiReadReg(bus, pinCs, pinBusy, 0x40, tscBuf, sizeof(tscBuf), true);
    spiReadReg(bus, pinCs, pinBusy, 0xA2, otpBuf, sizeof(otpBuf));
    spiReadReg(bus, pinCs, pinBusy, 0x20, lutReadBuf, sizeof(lutReadBuf));

    // 上电后再读 0x71 (FLG)，通过位变化实锤 3-wire SPI 读通路是否真实有效
    bus->beginTransaction();
    digitalWrite(pinCs, LOW);
    spiCmd(bus, 0x04);
    bus->wait();
    uint32_t ponMs = 0;
    waitBusyHigh(pinBusy, 5000, ponMs);
    digitalWrite(pinCs, HIGH);
    bus->endTransaction();

    spiReadReg(bus, pinCs, pinBusy, 0x71, flgAfter, sizeof(flgAfter));

    bus->beginTransaction();
    digitalWrite(pinCs, LOW);
    spiCmd(bus, 0x02);
    spiData(bus, 0x00);
    bus->wait();
    uint32_t pofMs = 0;
    waitBusyHigh(pinBusy, 5000, pofMs);
    digitalWrite(pinCs, HIGH);
    bus->endTransaction();

    Serial.println("\n[Phase2-A] 3-Wire SPI 读寄存器探测结果:");
    printHexLine("REV (芯片ID)",   0x70, revBuf, sizeof(revBuf));
    printHexLine("FLG (PON前)",     0x71, flgBefore, sizeof(flgBefore));
    printHexLine("FLG (PON后)",     0x71, flgAfter, sizeof(flgAfter));
    printHexLine("TSC (内置温度)",  0x40, tscBuf, sizeof(tscBuf));
    printHexLine("OTP/CHK",         0xA2, otpBuf, sizeof(otpBuf));
    printHexLine("LUT20 (试读8B)",  0x20, lutReadBuf, sizeof(lutReadBuf));
    bool spiReadAlive = (flgBefore[0] != flgAfter[0]) ||
                        (revBuf[0] != 0x00 && revBuf[0] != 0xFF);
    Serial.printf("  -> SPI 3-Wire 读通路判定: %s\n",
                  spiReadAlive ? "通畅 (捕获有效数据/状态变化!)" : "疑似未连通/全0或全FF");
    Serial.flush();

    // =========================================================================
    // Part B: 0x00 (PSR) 外部 LUT 切换位探测（7 组，全在 PLL=0x07 下执行）
    // =========================================================================
    struct PsrCase {
        const char* label;
        uint8_t psr0;
        uint8_t psr1;
        int lutMode; // 0=不写LUT(原厂OTP), 1=写全零LUT, 2=写1.2s平衡黑白LUT
    };

    static constexpr PsrCase kCases[7] = {
        { "1. 基准 5F,69 (OTP)",     0x5F, 0x69, 0 },
        { "2. 7F,69 + 空LUT(0)",     0x7F, 0x69, 1 },
        { "3. 7F,69 + 1.2s黑白LUT",  0x7F, 0x69, 2 },
        { "4. 5F,79 + 1.2s黑白LUT",  0x5F, 0x79, 2 },
        { "5. 5F,E9 + 1.2s黑白LUT",  0x5F, 0xE9, 2 },
        { "6. DF,69 + 1.2s黑白LUT",  0xDF, 0x69, 2 },
        { "7. 4F,69 (bit4=0 BW?)",   0x4F, 0x69, 0 },
    };

    ProbeTiming results[7];

    for (int i = 0; i < 7; ++i) {
        const auto& c = kCases[i];
        Serial.printf("\n[Phase2-B] >>> [%d/7] %s (PSR=0x%02X,0x%02X, lutMode=%d)\n",
                      i + 1, c.label, c.psr0, c.psr1, c.lutMode);
        Serial.flush();

        initEd2208WithCustomPsr(bus, pinCs, pinBusy, width, height, c.psr0, c.psr1, 0x07);
        if (c.lutMode == 1) {
            writeCustomBwLut(bus, pinCs, true);
        } else if (c.lutMode == 2) {
            writeCustomBwLut(bus, pinCs, false);
        }

        char subBuf[64];
        snprintf(subBuf, sizeof(subBuf), "PSR=%02X,%02X | PLL=0x07 | LUT=%s",
                 c.psr0, c.psr1, (c.lutMode == 0) ? "OTP" : (c.lutMode == 1 ? "ZERO" : "1.2s BW"));
        drawBwProbeCard(c.label, subBuf, (i % 2 == 1));
        transferBwFramebuffer(panel, bus, pinCs, width, height);

        results[i] = execPowerAndDrf(bus, pinCs, pinBusy, 0x00);

        Serial.printf("  -> 0x12->BUSY: %lu ms | PON=%lu ms | POF=%lu ms | asserted=%d | timeout=%d\n",
                      (unsigned long)results[i].refreshMs,
                      (unsigned long)results[i].powerOnMs,
                      (unsigned long)results[i].powerOffMs,
                      results[i].busyAsserted ? 1 : 0,
                      results[i].timedOut ? 1 : 0);
        Serial.flush();
        delay(1200);
    }

    Serial.println("\n==================== 阶段二 PSR 外部LUT 探针汇总 ====================");
    Serial.printf("  SPI读回: 0x70=%02X %02X %02X %02X | 0x71=%02X->%02X | 0x40=%02X %02X\n",
                  revBuf[0], revBuf[1], revBuf[2], revBuf[3],
                  flgBefore[0], flgAfter[0], tscBuf[0], tscBuf[1]);
    Serial.println("| # | 测试项                  | PSR   | 0x12->BUSY(ms) | 状态    |");
    Serial.println("|---|-------------------------|-------|----------------|---------|");
    for (int i = 0; i < 7; ++i) {
        const char* st = results[i].timedOut ? "TIMEOUT"
                       : (!results[i].busyAsserted ? "NO_BUSY"
                       : (results[i].refreshMs < 3000 ? "BREAKTHROUGH!" : "SAME_OTP"));
        Serial.printf("| %d | %-23s | %02X,%02X | %10lu ms  | %-13s |\n",
                      i + 1, kCases[i].label, kCases[i].psr0, kCases[i].psr1,
                      (unsigned long)results[i].refreshMs, st);
    }
    Serial.println("=====================================================================\n");
    Serial.flush();

    // 恢复原厂状态并在屏幕绘制汇总报告
    hwResetEd2208();
    M5.Display.wakeup();
    hal.setLedPattern(LED_PATTERN_OFF);
    hal.setHighPerformanceMode(false);

    hal.beginFrame();
    M5.Display.fillScreen(0xFFFFFF);
    M5.Display.fillRect(0, 0, 400, 48, 0x000000);
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.setTextColor(0xFFFFFF, 0x000000);
    M5.Display.drawString("阶段二: SPI & PSR LUT 探针报告", 14, 15);

    // SPI 读回信息栏
    M5.Display.drawRect(14, 56, 372, 54, 0x000000);
    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextColor(0x0000FF, 0xFFFFFF);
    char spiLine1[64], spiLine2[64];
    snprintf(spiLine1, sizeof(spiLine1), "SPI读: REV(70)=%02X %02X %02X %02X | TSC(40)=%02X %02X",
             revBuf[0], revBuf[1], revBuf[2], revBuf[3], tscBuf[0], tscBuf[1]);
    snprintf(spiLine2, sizeof(spiLine2), "FLG(71): PON前=%02X -> PON后=%02X | OTP(A2)=%02X %02X",
             flgBefore[0], flgAfter[0], otpBuf[0], otpBuf[1]);
    M5.Display.drawString(spiLine1, 22, 64);
    M5.Display.drawString(spiLine2, 22, 86);

    int y = 120;
    const int rowH = 54;
    const int gap = 6;
    for (int i = 0; i < 7; ++i) {
        M5.Display.drawRect(14, y, 372, rowH, 0x000000);
        bool hit = (!results[i].timedOut && results[i].refreshMs < 3000);
        if (hit) M5.Display.fillRect(15, y + 1, 6, rowH - 2, 0x008800);

        M5.Display.setFont(&fonts::efontCN_14_b);
        M5.Display.setTextColor(0x000000, 0xFFFFFF);
        M5.Display.drawString(kCases[i].label, 28, y + 18);

        char msStr[32];
        if (results[i].timedOut) snprintf(msStr, sizeof(msStr), "TIMEOUT");
        else if (!results[i].busyAsserted) snprintf(msStr, sizeof(msStr), "%lu ms(NO_B)", (unsigned long)results[i].refreshMs);
        else snprintf(msStr, sizeof(msStr), "%lu ms", (unsigned long)results[i].refreshMs);

        M5.Display.setTextColor(hit ? 0x008800 : (results[i].timedOut ? 0xFF0000 : 0x0000FF), 0xFFFFFF);
        M5.Display.drawRightString(msStr, 376, y + 18);
        y += rowH + gap;
    }

    M5.Display.fillRect(0, 552, 400, 48, 0x000000);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(0xFFFFFF, 0x000000);
    M5.Display.drawCenterString("完整日志已输出至串口 | 按任意键返回", 200, 568);
    hal.commitFrame(REFRESH_FAST);
}

void EpdPhase2Probe::runDrfAndPartialProbeSuite() {
    auto* panel = static_cast<lgfx::Panel_Device*>(M5.Display.getPanel());
    if (!panel || !panel->getBus()) {
        Serial.println("[Phase2] Error: Panel or SPI bus unavailable!");
        return;
    }
    lgfx::IBus* bus = panel->getBus();
    const auto& pcfg = panel->config();
    const int16_t pinCs = pcfg.pin_cs;
    const int16_t pinBusy = pcfg.pin_busy;
    const uint16_t width = pcfg.panel_width;
    const uint16_t height = pcfg.panel_height;

    HAL& hal = HAL::getInstance();
    hal.powerOnEpd();
    hal.setHighPerformanceMode(true);
    hal.setLedPattern(LED_PATTERN_REFRESHING);

    pinMode(pinCs, OUTPUT);
    digitalWrite(pinCs, HIGH);
    if (pinBusy >= 0) pinMode(pinBusy, INPUT_PULLUP);

    Serial.println("\n#############################################################");
    Serial.println("#   ED2208 阶段二探针套 2: 0x12 参数 + 局部刷新 (0x83/0x90) #");
    Serial.println("#############################################################");
    Serial.flush();

    struct DrfCase {
        const char* label;
        uint8_t drfParam;
        int partialMode; // 0=常规全屏, 1=0x83(PTLW), 2=0x91+0x90(PTL)+0x92
    };

    static constexpr DrfCase kCases[6] = {
        { "1. DRF 0x12 0x00 (参照)", 0x00, 0 },
        { "2. DRF 0x12 0x01",        0x01, 0 },
        { "3. DRF 0x12 0x02",        0x02, 0 },
        { "4. DRF 0x12 0x04",        0x04, 0 },
        { "5. 局部 0x83 (PTLW)",     0x00, 1 },
        { "6. 局部 0x91+0x90(PTL)",  0x00, 2 },
    };

    ProbeTiming results[6];

    for (int i = 0; i < 6; ++i) {
        const auto& c = kCases[i];
        Serial.printf("\n[Phase2-DRF] >>> [%d/6] %s\n", i + 1, c.label);
        Serial.flush();

        initEd2208WithCustomPsr(bus, pinCs, pinBusy, width, height, 0x5F, 0x69, 0x07);

        if (c.partialMode == 0) {
            char subBuf[48];
            snprintf(subBuf, sizeof(subBuf), "DRF param = 0x%02X | PLL = 0x07", c.drfParam);
            drawBwProbeCard(c.label, subBuf, (i % 2 == 1));
            transferBwFramebuffer(panel, bus, pinCs, width, height);
            results[i] = execPowerAndDrf(bus, pinCs, pinBusy, c.drfParam);
        } else {
            // 局部窗口 [x: 80..239 (160px = 80 bytes/row), y: 160..319 (160 rows)]
            const uint16_t xs = 80, xe = 239, ys = 160, ye = 319;
            const uint16_t pw = xe - xs + 1; // 160
            const uint16_t ph = ye - ys + 1; // 160
            const uint32_t rowBytes = pw >> 1; // 80 bytes
            uint8_t rowBuf[80];
            // 填充纯黑块（0x00）便于肉眼直接分辨局部是否变化
            memset(rowBuf, 0x00, sizeof(rowBuf));

            bus->beginTransaction();
            digitalWrite(pinCs, LOW);
            if (c.partialMode == 1) {
                // 0x83 PTLW 探测格式 (2B xs, 2B xe, 2B ys, 2B ye, 1B scan)
                uint8_t ptlw[] = {
                    (uint8_t)(xs >> 8), (uint8_t)(xs & 0xFF),
                    (uint8_t)(xe >> 8), (uint8_t)(xe & 0xFF),
                    (uint8_t)(ys >> 8), (uint8_t)(ys & 0xFF),
                    (uint8_t)(ye >> 8), (uint8_t)(ye & 0xFF),
                    0x01
                };
                spiCmdBytes(bus, 0x83, ptlw, sizeof(ptlw));
            } else {
                // 标准 UC/SPD 0x91 (Partial In) + 0x90 (Partial Window)
                spiCmd(bus, 0x91);
                uint8_t ptl[] = {
                    (uint8_t)(xs >> 8), (uint8_t)(xs & 0xFF),
                    (uint8_t)(xe >> 8), (uint8_t)(xe & 0xFF),
                    (uint8_t)(ys >> 8), (uint8_t)(ys & 0xFF),
                    (uint8_t)(ye >> 8), (uint8_t)(ye & 0xFF),
                    0x01
                };
                spiCmdBytes(bus, 0x90, ptl, sizeof(ptl));
            }
            spiCmd(bus, 0x10);
            for (uint16_t r = 0; r < ph; ++r) {
                bus->writeBytes(rowBuf, rowBytes, true, false);
            }
            bus->wait();
            digitalWrite(pinCs, HIGH);
            bus->endTransaction();

            results[i] = execPowerAndDrf(bus, pinCs, pinBusy, 0x00);

            if (c.partialMode == 2) {
                bus->beginTransaction();
                digitalWrite(pinCs, LOW);
                spiCmd(bus, 0x92); // Partial Out
                bus->wait();
                digitalWrite(pinCs, HIGH);
                bus->endTransaction();
            }
        }

        Serial.printf("  -> 0x12->BUSY: %lu ms | PON=%lu ms | POF=%lu ms | asserted=%d | timeout=%d\n",
                      (unsigned long)results[i].refreshMs,
                      (unsigned long)results[i].powerOnMs,
                      (unsigned long)results[i].powerOffMs,
                      results[i].busyAsserted ? 1 : 0,
                      results[i].timedOut ? 1 : 0);
        Serial.flush();
        delay(1200);
    }

    Serial.println("\n================ 阶段二 DRF & 局部刷新探针汇总 ================");
    Serial.println("| # | 测试项                  | 0x12->BUSY(ms) | 状态          |");
    Serial.println("|---|-------------------------|----------------|---------------|");
    for (int i = 0; i < 6; ++i) {
        const char* st = results[i].timedOut ? "TIMEOUT"
                       : (!results[i].busyAsserted ? "NO_BUSY"
                       : (results[i].refreshMs < 6000 ? "FASTER!" : "SAME_7.2s"));
        Serial.printf("| %d | %-23s | %10lu ms  | %-13s |\n",
                      i + 1, kCases[i].label,
                      (unsigned long)results[i].refreshMs, st);
    }
    Serial.println("===============================================================\n");
    Serial.flush();

    hwResetEd2208();
    M5.Display.wakeup();
    hal.setLedPattern(LED_PATTERN_OFF);
    hal.setHighPerformanceMode(false);

    hal.beginFrame();
    M5.Display.fillScreen(0xFFFFFF);
    M5.Display.fillRect(0, 0, 400, 48, 0x000000);
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.setTextColor(0xFFFFFF, 0x000000);
    M5.Display.drawString("阶段二: 0x12 & 局部刷新报告", 14, 15);

    int y = 66;
    for (int i = 0; i < 6; ++i) {
        M5.Display.drawRect(14, y, 372, 68, 0x000000);
        bool hit = (!results[i].timedOut && results[i].refreshMs < 6000);
        if (hit) M5.Display.fillRect(15, y + 1, 6, 66, 0x008800);

        M5.Display.setFont(&fonts::efontCN_14_b);
        M5.Display.setTextColor(0x000000, 0xFFFFFF);
        M5.Display.drawString(kCases[i].label, 28, y + 24);

        char msStr[32];
        if (results[i].timedOut) snprintf(msStr, sizeof(msStr), "TIMEOUT");
        else if (!results[i].busyAsserted) snprintf(msStr, sizeof(msStr), "%lu ms(NO_B)", (unsigned long)results[i].refreshMs);
        else snprintf(msStr, sizeof(msStr), "%lu ms", (unsigned long)results[i].refreshMs);

        M5.Display.setTextColor(hit ? 0x008800 : (results[i].timedOut ? 0xFF0000 : 0x0000FF), 0xFFFFFF);
        M5.Display.drawRightString(msStr, 376, y + 24);
        y += 78;
    }

    M5.Display.fillRect(0, 552, 400, 48, 0x000000);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(0xFFFFFF, 0x000000);
    M5.Display.drawCenterString("完整日志已输出至串口 | 按任意键返回", 200, 568);
    hal.commitFrame(REFRESH_FAST);
}
