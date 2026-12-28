#pragma once

#include <Arduino.h>
#include <M5Unified.h>
#include <vector>

struct BatteryStatus {
    int percentage = -1;       // 0 - 100% (-1 if unavailable)
    float voltage = 0.0f;      // in Volts (e.g. 3.7f)
    bool is_charging = false;
};

struct BatterySample {
    uint32_t timestamp = 0;    // Unix epoch seconds (or 0 if RTC not synced yet)
    uint8_t percentage = 0;    // 0..100
    bool is_charging = false;
};

struct DateTimeInfo {
    uint16_t year = 2000;
    uint8_t month = 1;
    uint8_t day = 1;
    uint8_t hour = 0;
    uint8_t minute = 0;
    uint8_t second = 0;
    bool valid = false;
    String toIsoString() const;
};

struct EnvSensorData {
    float temperature = 0.0f; // in Celsius
    float humidity = 0.0f;    // in % RH
    bool valid = false;
};

struct EnvSample {
    uint32_t timestamp = 0;   // Unix epoch seconds (or 0 if RTC not synced yet)
    float temperature = 0.0f; // in Celsius
    float humidity = 0.0f;    // in % RH
};

enum ScreenRefreshMode {
    REFRESH_FULL_COLOR = 0, // 总界面深度保养模式（首页封面/电子相册/手动清影 -> 原厂 50Hz PLL 0x08 ~16s）
    REFRESH_FAST = 1        // 日常阅读与交互模式（文章/电子书/目录/书架/菜单 -> 100Hz PLL 0x07 ~8.3s 无损全彩）
};

enum DisplaySpeedProfile {
    DISPLAY_SPEED_PLL_100HZ = 0, // 默认推荐：日常 PLL 0x07 (~8.3s 全彩无残影)，回封面/相框自动 0x08 深度保养
    DISPLAY_SPEED_STD_50HZ  = 1, // 全场景原厂 50Hz 基准波形 (PLL 0x08, ~16s)
    DISPLAY_SPEED_TURBO_CUT = 2  // 实验性硬件截断快刷 (~1.5s，每 3 页自动全刷)
};

enum LedPattern {
    LED_PATTERN_OFF = 0,
    LED_PATTERN_SYNCING,     // Cyan-blue smooth dual-LED breathing (Wi-Fi sync in progress)
    LED_PATTERN_REFRESHING,  // Warm amber pulse (Spectra 6 e-paper hardware refresh in progress)
    LED_PATTERN_SUCCESS,     // Emerald green solid for 1.5s then off
    LED_PATTERN_ERROR        // Red fast blink alert
};

class HAL {
public:
    static HAL& getInstance();

    // Hardware initialization
    bool init();

    // LED Pattern State Machine (runs on background FreeRTOS task, fully non-blocking!)
    void setLedPattern(LedPattern pattern);

    // Display Operations (Spectra 6 400x600 — Offscreen PSRAM Framebuffer + Fast Refresh Engine)
    void beginFrame();
    void commitFrame(ScreenRefreshMode mode = REFRESH_FULL_COLOR);
    void clearDisplay(uint32_t color = 0xFFFFFF);
    void showStatusMessage(const String& title, const String& subtitle, const String& detail = "");
    void refreshScreen(bool fullRefresh = false);
    void triggerDeepClean();
    void runRefreshBenchmark();
    void setTurboTruncateMs(uint32_t ms);
    uint32_t getTurboTruncateMs() const;
    void setMaxFastFlips(uint32_t count);
    uint32_t getMaxFastFlips() const;
    void setFastFlipEnabled(bool enabled);
    bool isFastFlipEnabled() const;
    void setDisplaySpeedProfile(DisplaySpeedProfile profile);
    DisplaySpeedProfile getDisplaySpeedProfile() const;
    void cycleDisplaySpeedProfile();
    int getDisplayWidth() const { return 400; }
    int getDisplayHeight() const { return 600; }

    // Physical Buttons Mapping for M5PaperColor:
    // Btn UP   : GPIO 10 (侧面上键 / M5.BtnA)
    // Btn DOWN : GPIO 9  (侧面下键 / M5.BtnB)
    // Btn TOP  : GPIO 1  (机身顶部键 / M5.BtnC)
    void updateButtons();
    bool isBtnUpClicked();
    bool isBtnUpHeld();
    bool isBtnDownClicked();
    bool isBtnDownHeld();
    bool isBtnTopClicked();
    bool isBtnTopHeld();

    // Legacy / simple pressed checks
    bool isBtnUpPressed();
    bool isBtnDownPressed();
    bool isBtnTopPressed();

    // Compatibility aliases
    bool isBtnAPressed();
    bool isBtnBPressed();
    bool isBtnCPressed();

    // Environmental Sensor (SHT40 on Internal I2C, addr 0x44)
    EnvSensorData getEnvData();
    void getEnvHistory(std::vector<EnvSample>& outSamples) const;

    // Power, Battery & Silent-Reading RGB LED Helpers (M5PM1 + GPIO21)
    BatteryStatus getBatteryStatus();
    void getBatteryHistory(std::vector<BatterySample>& outSamples) const;
    void setHighPerformanceMode(bool high);
    void powerOnEpd();
    void powerOffEpd();
    void setSdCardPower(bool enable);
    bool hasPendingWakeEvent() const;
    void setLedStatus(bool on);
    void setRgbLed(uint8_t r, uint8_t g, uint8_t b, uint8_t brightness = 220);
    void turnOffLed();
    void flashKeyFeedback();
    void flashBoundaryWarning();
    void flushKeyBuffer();

    // RTC
    DateTimeInfo getRTCDateTime();
    void setRTCDateTime(uint16_t year, uint8_t month, uint8_t day, uint8_t hour, uint8_t minute, uint8_t second);
    void syncRTCFromISO(const String& isoTime);

    // Sleep
    bool enterLightSleep(uint32_t sleepSeconds);
    void enterDeepSleep(uint32_t sleepSeconds);

    // Device Identity
    String getMacAddress();

private:
    HAL() = default;
    ~HAL() = default;
    HAL(const HAL&) = delete;
    HAL& operator=(const HAL&) = delete;

    bool _initialized = false;
};


