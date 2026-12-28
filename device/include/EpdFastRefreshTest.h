#pragma once

#include <Arduino.h>
#include <stdint.h>

struct EpdRegTestConfig {
    const char* name;
    const char* shortLabel;
    bool forceTemp;             // true: 写入 0xE0=ccsetVal + 0xE5=fakeTempC; false: 写入 0xE0=0x00
    bool injectInInit;          // true: 在硬件复位后、0xAA 解锁后且 0x00(PSR) 前提前注入 0xE0/0xE5 & 0x30
    uint8_t ccsetVal;           // 0xE0 寄存器值 (默认 0x02)
    uint8_t fakeTempC;          // 0xE5 伪造温度值 (0x00=0°C, 0x05=5°C, 0x32=50°C, 0x3C=60°C)
    bool overridePll;           // true: 写入 0x30=pllValue; false: 保持原厂 0x08
    uint8_t pllValue;           // 0x30 PLL 寄存器值 (Panel_ED2208 原厂默认 0x08)
};

struct EpdRegTestResult {
    bool executed;
    bool ok;
    bool timedOut;
    bool busyAsserted;           // 发送 0x12 后 BUSY(GPIO11) 是否真的拉低
    uint32_t transferMs;         // 0x10 帧数据 SPI 写入耗时 (ms)
    uint32_t powerOnMs;          // 0x04 POWER_ON 到 BUSY 释放耗时 (ms)
    uint32_t busyAssertDelayMs;  // 发送 0x12 到 BUSY(GPIO11) 拉低延迟 (ms)
    uint32_t refreshBusyMs;      // 核心指标：从触发 0x12 到 BUSY 引脚释放的实际耗时 (ms)
    uint32_t busyLowDurationMs;  // BUSY 保持低电平的纯物理波形时长 (ms)
    uint32_t powerOffMs;         // 0x02 POWER_OFF 到 BUSY 释放耗时 (ms)
    uint32_t totalMs;            // 端到端总耗时 (ms)
};

class EpdFastRefreshTest {
public:
    static constexpr int SINGLE_PRESET_COUNT = 4; // 单测快捷项: 0x08 / 0x07 / 0x06 / 0x05
    static constexpr int PLL_SWEEP_COUNT = 12;    // 高位摸顶扫频: 0x07(参照), 0x09~0x0F, 0x17, 0x27, 0x37, 0x77
    static constexpr int TEMP_PROBE_COUNT = 5;    // 温度深度探测: 基准, 5°C(Pre12), 0°C(InInit), 50°C(InInit), 60°C+PLL07(InInit)

    static EpdFastRefreshTest& getInstance();

    // 获取单测快捷预设与最近一次实测结果
    const EpdRegTestConfig& getSinglePreset(int index) const;
    const EpdRegTestResult& getSingleResult(int index) const;

    // 底层 SPI 单次测试核心接口
    EpdRegTestResult runSingleTest(const EpdRegTestConfig& cfg, bool renderTestPattern = true);

    // 运行指定单测快捷项 (0..3)
    EpdRegTestResult runSinglePresetTest(int presetIndex);

    // 一键 PLL 0x30 高位摸顶扫频 (0x07 参照 + 0x09~0x0F + 0x17/0x27/0x37/0x77，共 12 组)
    void runPllSweepSuite();

    // 一键 0xE0/0xE5 温度寄存器深度实锤探测 (低温验证 + 0xAA后提前注入验证 + 与PLL0x07叠加，共 5 组)
    void runTempProbeSuite();

    // 保留旧接口（兼容串口指令）
    void runFullComparisonSuite() { runPllSweepSuite(); }
    EpdRegTestResult runPresetTest(int presetIndex) { return runSinglePresetTest(presetIndex); }
    EpdRegTestResult runCustomTest(bool forceTemp, uint8_t tempVal, bool overridePll, uint8_t pllVal);

private:
    EpdFastRefreshTest() = default;
    ~EpdFastRefreshTest() = default;
    EpdFastRefreshTest(const EpdFastRefreshTest&) = delete;
    EpdFastRefreshTest& operator=(const EpdFastRefreshTest&) = delete;

    void drawTestPattern(const EpdRegTestConfig& cfg);
    void printResultToSerial(const EpdRegTestConfig& cfg, const EpdRegTestResult& res) const;

    EpdRegTestResult _singleResults[SINGLE_PRESET_COUNT] = {};
    EpdRegTestResult _pllSweepResults[PLL_SWEEP_COUNT] = {};
    EpdRegTestResult _tempProbeResults[TEMP_PROBE_COUNT] = {};
};
