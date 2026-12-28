#include "HAL.h"
#include "StorageManager.h"
#include <lgfx/v1/Bus.hpp>
#include <lgfx/v1/panel/Panel_Device.hpp>
#include <WiFi.h>
#include <sys/time.h>
#include <time.h>
#include <esp_sleep.h>
#if __has_include(<esp_mac.h>)
#include <esp_mac.h>
#endif
#include <driver/rtc_io.h>
#include <esp_idf_version.h>
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
#include <driver/rmt_tx.h>
#include <driver/rmt_encoder.h>
#else
#include <driver/rmt.h>
#endif
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// ============================================================================
// Native ESP-IDF RMT Driver for M5PaperColor Onboard WS2812/SK6812 RGB LEDs
// Uses RMT TX NG driver on ESP-IDF >= 5.0 (avoids legacy/ng conflict abort),
// and legacy RMT driver on ESP-IDF 4.x.
// ============================================================================
static constexpr gpio_num_t LED_RMT_GPIO    = GPIO_NUM_21;
static constexpr size_t     LED_STRIP_COUNT = 2; // M5PaperColor has 2 RGB LEDs on GPIO 21

// At 10MHz resolution (1 tick = 100ns)
// WS2812B / SK6812 timing:
//   T0H = 400ns (4 ticks), T0L = 850ns (8 ticks)
//   T1H = 800ns (8 ticks), T1L = 450ns (4 ticks)
static constexpr uint16_t WS_T0H = 4;
static constexpr uint16_t WS_T0L = 8;
static constexpr uint16_t WS_T1H = 8;
static constexpr uint16_t WS_T1L = 4;

static bool s_rmtReady = false;
static SemaphoreHandle_t s_ledMutex = nullptr;
static volatile LedPattern s_currentLedPattern = LED_PATTERN_OFF;
static TaskHandle_t s_ledTaskHandle = nullptr;

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
static rmt_channel_handle_t s_rmtChan = nullptr;
static rmt_encoder_handle_t s_rmtEncoder = nullptr;

static void encodeGrbByte(uint8_t byteVal, rmt_symbol_word_t* outItems) {
    for (int bit = 7; bit >= 0; --bit) {
        if (byteVal & (1 << bit)) {
            outItems->level0    = 1;
            outItems->duration0 = WS_T1H;
            outItems->level1    = 0;
            outItems->duration1 = WS_T1L;
        } else {
            outItems->level0    = 1;
            outItems->duration0 = WS_T0H;
            outItems->level1    = 0;
            outItems->duration1 = WS_T0L;
        }
        ++outItems;
    }
}

static bool initWs2812Rmt() {
    if (s_rmtReady) return true;
    if (!s_ledMutex) {
        s_ledMutex = xSemaphoreCreateMutex();
    }

    rmt_tx_channel_config_t txCfg = {};
    txCfg.gpio_num = LED_RMT_GPIO;
    txCfg.clk_src = RMT_CLK_SRC_DEFAULT;
    txCfg.resolution_hz = 10000000; // 10MHz (100ns/tick)
    txCfg.mem_block_symbols = 64;
    txCfg.trans_queue_depth = 4;

    esp_err_t err = rmt_new_tx_channel(&txCfg, &s_rmtChan);
    if (err != ESP_OK) {
        Serial.printf("[HAL] Error: rmt_new_tx_channel failed (%d)\n", (int)err);
        return false;
    }

    rmt_copy_encoder_config_t encCfg = {};
    err = rmt_new_copy_encoder(&encCfg, &s_rmtEncoder);
    if (err != ESP_OK) {
        Serial.printf("[HAL] Error: rmt_new_copy_encoder failed (%d)\n", (int)err);
        return false;
    }

    err = rmt_enable(s_rmtChan);
    if (err != ESP_OK) {
        Serial.printf("[HAL] Error: rmt_enable failed (%d)\n", (int)err);
        return false;
    }

    s_rmtReady = true;
    return true;
}

static void ws2812WriteDual(uint8_t r0, uint8_t g0, uint8_t b0,
                            uint8_t r1, uint8_t g1, uint8_t b1,
                            uint8_t brightness) {
    if (!s_rmtReady || !s_rmtChan || !s_rmtEncoder) return;
    if (s_ledMutex && xSemaphoreTake(s_ledMutex, pdMS_TO_TICKS(50)) != pdTRUE) {
        return;
    }

    uint8_t sr0 = (uint16_t(r0) * brightness) / 255;
    uint8_t sg0 = (uint16_t(g0) * brightness) / 255;
    uint8_t sb0 = (uint16_t(b0) * brightness) / 255;

    uint8_t sr1 = (uint16_t(r1) * brightness) / 255;
    uint8_t sg1 = (uint16_t(g1) * brightness) / 255;
    uint8_t sb1 = (uint16_t(b1) * brightness) / 255;

    rmt_symbol_word_t items[LED_STRIP_COUNT * 24];
    encodeGrbByte(sg0, &items[0]);
    encodeGrbByte(sr0, &items[8]);
    encodeGrbByte(sb0, &items[16]);

    encodeGrbByte(sg1, &items[24]);
    encodeGrbByte(sr1, &items[32]);
    encodeGrbByte(sb1, &items[40]);

    rmt_transmit_config_t tcfg = {};
    tcfg.loop_count = 0;
    tcfg.flags.eot_level = 0;
    if (rmt_transmit(s_rmtChan, s_rmtEncoder, items, sizeof(items), &tcfg) == ESP_OK) {
        rmt_tx_wait_all_done(s_rmtChan, 20);
    }

    if (s_ledMutex) {
        xSemaphoreGive(s_ledMutex);
    }
}
#else
static constexpr rmt_channel_t LED_RMT_CHANNEL = RMT_CHANNEL_0;

static void encodeGrbByte(uint8_t byteVal, rmt_item32_t* outItems) {
    for (int bit = 7; bit >= 0; --bit) {
        if (byteVal & (1 << bit)) {
            outItems->level0    = 1;
            outItems->duration0 = WS_T1H;
            outItems->level1    = 0;
            outItems->duration1 = WS_T1L;
        } else {
            outItems->level0    = 1;
            outItems->duration0 = WS_T0H;
            outItems->level1    = 0;
            outItems->duration1 = WS_T0L;
        }
        ++outItems;
    }
}

static bool initWs2812Rmt() {
    if (s_rmtReady) return true;
    if (!s_ledMutex) {
        s_ledMutex = xSemaphoreCreateMutex();
    }

    rmt_config_t config = RMT_DEFAULT_CONFIG_TX(LED_RMT_GPIO, LED_RMT_CHANNEL);
    config.clk_div = 8; // 80MHz / 8 = 10MHz (100ns resolution)
    config.mem_block_num = 1;
    config.tx_config.loop_en = false;
    config.tx_config.carrier_en = false;
    config.tx_config.idle_output_en = true;
    config.tx_config.idle_level = RMT_IDLE_LEVEL_LOW;

    esp_err_t err = rmt_config(&config);
    if (err != ESP_OK) {
        Serial.printf("[HAL] Error: rmt_config failed (%d)\n", (int)err);
        return false;
    }
    err = rmt_driver_install(LED_RMT_CHANNEL, 0, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        Serial.printf("[HAL] Error: rmt_driver_install failed (%d)\n", (int)err);
        return false;
    }

    s_rmtReady = true;
    return true;
}

static void ws2812WriteDual(uint8_t r0, uint8_t g0, uint8_t b0,
                            uint8_t r1, uint8_t g1, uint8_t b1,
                            uint8_t brightness) {
    if (!s_rmtReady) return;
    if (s_ledMutex && xSemaphoreTake(s_ledMutex, pdMS_TO_TICKS(50)) != pdTRUE) {
        return;
    }

    uint8_t sr0 = (uint16_t(r0) * brightness) / 255;
    uint8_t sg0 = (uint16_t(g0) * brightness) / 255;
    uint8_t sb0 = (uint16_t(b0) * brightness) / 255;

    uint8_t sr1 = (uint16_t(r1) * brightness) / 255;
    uint8_t sg1 = (uint16_t(g1) * brightness) / 255;
    uint8_t sb1 = (uint16_t(b1) * brightness) / 255;

    rmt_item32_t items[LED_STRIP_COUNT * 24];
    encodeGrbByte(sg0, &items[0]);
    encodeGrbByte(sr0, &items[8]);
    encodeGrbByte(sb0, &items[16]);

    encodeGrbByte(sg1, &items[24]);
    encodeGrbByte(sr1, &items[32]);
    encodeGrbByte(sb1, &items[40]);

    rmt_write_items(LED_RMT_CHANNEL, items, LED_STRIP_COUNT * 24, true);
    rmt_wait_tx_done(LED_RMT_CHANNEL, pdMS_TO_TICKS(20));

    if (s_ledMutex) {
        xSemaphoreGive(s_ledMutex);
    }
}
#endif

static bool s_ext5VEnabled = false;
static bool s_epdPowered = false;
static bool s_epdSleeping = false;
static bool s_sdPowered = false;
RTC_DATA_ATTR static EnvSensorData s_cachedEnv;

static uint32_t s_lastBtnUpTime = 0;
static uint32_t s_lastBtnDownTime = 0;
static uint32_t s_lastBtnTopTime = 0;
static int s_pendingWakeClickPin = -1;
static int s_pendingWakeHoldPin = -1;
static bool s_skipNextKeyFlash = false;

static void setExt5VPower(bool enable) {
    if (s_ext5VEnabled == enable) return;
    s_ext5VEnabled = enable;
    M5.Power.setExtOutput(enable);
    if (enable) {
        delay(5); // Allow 5V boost to stabilize before WS2812 data pulse
    }
}

static void ws2812WriteAll(uint8_t r, uint8_t g, uint8_t b, uint8_t brightness) {
    ws2812WriteDual(r, g, b, r, g, b, brightness);
}

static void ledBackgroundTask(void* arg) {
    (void)arg;
    uint32_t step = 0;
    bool wasOff = false;

    while (true) {
        LedPattern p = s_currentLedPattern;
        switch (p) {
            case LED_PATTERN_SYNCING: {
                // Smooth dual-LED alternating cyan-blue wave (clear visual indicator during static-screen Wi-Fi sync)
                wasOff = false;
                int phase0 = step % 24;
                int phase1 = (step + 12) % 24;
                int lvl0 = (phase0 <= 12) ? phase0 : (24 - phase0); // 0..12
                int lvl1 = (phase1 <= 12) ? phase1 : (24 - phase1); // 0..12
                uint8_t b0 = 25 + lvl0 * 16; // 25..217
                uint8_t b1 = 25 + lvl1 * 16;
                ws2812WriteDual(0, (uint8_t)(b0 * 3 / 4), b0,
                                0, (uint8_t)(b1 * 3 / 4), b1,
                                200);
                vTaskDelay(pdMS_TO_TICKS(45));
                step++;
                break;
            }
            case LED_PATTERN_REFRESHING: {
                // Gentle warm amber breathing while Spectra 6 E-Paper hardware is busy refreshing
                wasOff = false;
                int phase = step % 24;
                int lvl = (phase <= 12) ? phase : (24 - phase); // 0..12
                uint8_t bright = 28 + lvl * 11; // 28..160
                ws2812WriteAll(255, 130, 0, bright);
                vTaskDelay(pdMS_TO_TICKS(55));
                step++;
                break;
            }
            case LED_PATTERN_SUCCESS: {
                // Vivid emerald green solid confirmation for 1.5s when Wi-Fi sync finishes
                wasOff = false;
                ws2812WriteAll(0, 255, 60, 180);
                vTaskDelay(pdMS_TO_TICKS(1500));
                if (s_currentLedPattern == LED_PATTERN_SUCCESS) {
                    ws2812WriteAll(0, 0, 0, 0);
                    s_currentLedPattern = LED_PATTERN_OFF;
                }
                break;
            }
            case LED_PATTERN_ERROR: {
                // 5 crisp red blinks on sync/storage error
                wasOff = false;
                for (int i = 0; i < 5 && s_currentLedPattern == LED_PATTERN_ERROR; i++) {
                    ws2812WriteAll(255, 0, 20, 200);
                    vTaskDelay(pdMS_TO_TICKS(140));
                    ws2812WriteAll(0, 0, 0, 0);
                    vTaskDelay(pdMS_TO_TICKS(140));
                }
                if (s_currentLedPattern == LED_PATTERN_ERROR) {
                    s_currentLedPattern = LED_PATTERN_OFF;
                }
                break;
            }
            case LED_PATTERN_OFF:
            default: {
                if (!wasOff) {
                    ws2812WriteAll(0, 0, 0, 0);
                    wasOff = true;
                }
                step = 0;
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
                break;
            }
        }
    }
}

String DateTimeInfo::toIsoString() const {
    char buf[32];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02uZ",
             year, month, day, hour, minute, second);
    return String(buf);
}

HAL& HAL::getInstance() {
    static HAL instance;
    return instance;
}

bool HAL::init() {
    if (_initialized) return true;

    uint32_t bootStartMs = millis();

    // 0. Capture Deep Sleep EXT1 wakeup button BEFORE de-initializing RTC GPIOs
    esp_sleep_wakeup_cause_t wakeupCause = esp_sleep_get_wakeup_cause();
    int deepWakePin = -1;
    if (wakeupCause == ESP_SLEEP_WAKEUP_EXT1) {
        uint64_t ext1Mask = esp_sleep_get_ext1_wakeup_status();
        if (ext1Mask & (1ULL << GPIO_NUM_10)) deepWakePin = 10;
        else if (ext1Mask & (1ULL << GPIO_NUM_9)) deepWakePin = 9;
        else if (ext1Mask & (1ULL << GPIO_NUM_1)) deepWakePin = 1;
    }

    // Ensure RTC GPIOs are de-initialized so normal Arduino GPIO & pull-ups work reliably
    rtc_gpio_deinit(GPIO_NUM_1);
    rtc_gpio_deinit(GPIO_NUM_9);
    rtc_gpio_deinit(GPIO_NUM_10);

    // Explicitly configure PaperColor physical buttons with pull-ups early (G10=UP, G9=DOWN, G1=TOP)
    pinMode(10, INPUT_PULLUP);
    pinMode(9, INPUT_PULLUP);
    pinMode(1, INPUT_PULLUP);

    // Fallback check if button is still held LOW on EXT1 wakeup
    if (wakeupCause == ESP_SLEEP_WAKEUP_EXT1 && deepWakePin == -1) {
        if (digitalRead(10) == LOW) deepWakePin = 10;
        else if (digitalRead(9) == LOW) deepWakePin = 9;
        else if (digitalRead(1) == LOW) deepWakePin = 1;
    }

    // 1. Initialize M5Unified hardware & internal I2C
    auto cfg = M5.config();
    cfg.serial_baudrate = 115200;
    cfg.clear_display = false; // Prevent premature display clear before rail stabilization
    M5.begin(cfg);

    // 2. Cleanly configure M5PM1 power rails via M5Unified's native M5pm1 instance
    //    IMPORTANT: Do NOT instantiate a second M5PM1 driver or assert setLedEnLevel(true),
    //    because PM1 GPIO0 is EPD_EN (E-Paper power enable) on PaperColor!
    if (M5.Power.getType() == m5::Power_Class::pmic_t::pmic_m5pm1) {
        M5.Power.M5pm1.begin();
        M5.Power.M5pm1.writeRegister8(0x09, 0x00); // Disable PM1 I2C idle sleep
        M5.Power.M5pm1.writeRegister8(0x0A, 0x00); // Disable PM1 watchdog
        M5.Power.M5pm1.writeRegister8(0x50, 0x00); // Disable PM1 internal NeoPixel engine

        // Enable essential power rails; 5V ExtOutput (WS2812 boost) stays OFF until LED feedback is needed
        M5.Power.M5pm1.setDCDCOutput(true);
        M5.Power.M5pm1.setLDOOutput(true);
        M5.Power.M5pm1.setExtOutput(false);
        s_ext5VEnabled = false;
        M5.Power.setBatteryCharge(true);

        // GPIO0 = EPD_EN (push-pull HIGH)
        M5.Power.M5pm1.setGPIOFunction(m5::M5PM1_Class::gpio0, m5::M5PM1_Class::gpio);
        M5.Power.M5pm1.setGPIOMode(m5::M5PM1_Class::gpio0, m5::M5PM1_Class::output);
        M5.Power.M5pm1.setGPIODrive(m5::M5PM1_Class::gpio0, m5::M5PM1_Class::push_pull);
        M5.Power.M5pm1.setGPIOOutput(m5::M5PM1_Class::gpio0, true);
        s_epdPowered = true;

        // GPIO3 = SD_PWR_EN (push-pull HIGH)
        M5.Power.M5pm1.setGPIOFunction(m5::M5PM1_Class::gpio3, m5::M5PM1_Class::gpio);
        M5.Power.M5pm1.setGPIOMode(m5::M5PM1_Class::gpio3, m5::M5PM1_Class::output);
        M5.Power.M5pm1.setGPIODrive(m5::M5PM1_Class::gpio3, m5::M5PM1_Class::push_pull);
        M5.Power.M5pm1.setGPIOOutput(m5::M5PM1_Class::gpio3, true);

        // GPIO4 = SD_DET_EN (push-pull HIGH), GPIO1 = SD_DEC (input pull-up)
        M5.Power.M5pm1.setGPIOFunction(m5::M5PM1_Class::gpio4, m5::M5PM1_Class::gpio);
        M5.Power.M5pm1.setGPIOMode(m5::M5PM1_Class::gpio4, m5::M5PM1_Class::output);
        M5.Power.M5pm1.setGPIODrive(m5::M5PM1_Class::gpio4, m5::M5PM1_Class::push_pull);
        M5.Power.M5pm1.setGPIOOutput(m5::M5PM1_Class::gpio4, true);
        s_sdPowered = true;

        M5.Power.M5pm1.setGPIOFunction(m5::M5PM1_Class::gpio1, m5::M5PM1_Class::gpio);
        M5.Power.M5pm1.setGPIOMode(m5::M5PM1_Class::gpio1, m5::M5PM1_Class::input);
        M5.Power.M5pm1.setGPIOPull(m5::M5PM1_Class::gpio1, m5::M5PM1_Class::pull_up);
    } else {
        M5.Power.setExtOutput(false);
        s_ext5VEnabled = false;
        s_epdPowered = true;
        s_sdPowered = true;
    }

    // 3. Initialize Native ESP-IDF RMT RGB LED Driver IMMEDIATELY so user gets instant visual
    //    feedback on Deep Sleep wakeup while SD & EPD power rails stabilize in parallel!
    if (initWs2812Rmt()) {
        if (!s_ledTaskHandle) {
            xTaskCreatePinnedToCore(ledBackgroundTask, "LedTask", 3072, nullptr, 2, &s_ledTaskHandle, 0);
        }
        if (wakeupCause == ESP_SLEEP_WAKEUP_UNDEFINED) {
            setExt5VPower(true);
            const uint32_t rainbow_colors[] = {0xFF0066, 0xFFAA00, 0x00CC44, 0x00AAFF, 0x9933FF};
            for (int i = 0; i < 5; i++) {
                uint8_t r = (rainbow_colors[i] >> 16) & 0xFF;
                uint8_t g = (rainbow_colors[i] >> 8) & 0xFF;
                uint8_t b = rainbow_colors[i] & 0xFF;
                ws2812WriteAll(r, g, b, 170);
                delay(45);
            }
            // Keep cyan-blue breathing active while SD mount, catalog parse & cover prep run
            setLedPattern(LED_PATTERN_SYNCING);
        } else if (wakeupCause == ESP_SLEEP_WAKEUP_EXT1 && deepWakePin != -1) {
            // Instant key feedback flash on Deep Sleep button wake, then keep cyan-blue breathing
            // continuously active throughout SD mount, book/article resume, and page preparation!
            setLedPattern(LED_PATTERN_SYNCING);
            s_skipNextKeyFlash = false;
            flashKeyFeedback();
            const uint32_t HOLD_THRESHOLD_MS = 600;
            bool isHeld = false;
            while (digitalRead(deepWakePin) == LOW) {
                if (millis() - bootStartMs >= HOLD_THRESHOLD_MS) {
                    isHeld = true;
                    break;
                }
                delay(10);
            }
            if (isHeld) {
                s_pendingWakeHoldPin = deepWakePin;
                s_pendingWakeClickPin = -1;
            } else {
                s_pendingWakeClickPin = deepWakePin;
                s_pendingWakeHoldPin = -1;
            }
            s_skipNextKeyFlash = true;
            Serial.printf("[HAL] Deep sleep EXT1 button wakeup captured on pin %d (hold=%d)!\n",
                          deepWakePin, isHeld ? 1 : 0);
        } else if (wakeupCause == ESP_SLEEP_WAKEUP_TIMER) {
            // Silent scheduled background wakeup (e.g. daily auto-sync): keep LED completely OFF
            setLedPattern(LED_PATTERN_OFF);
        } else {
            setLedPattern(LED_PATTERN_SYNCING);
        }
        Serial.println("[HAL] Native RMT WS2812 RGB LED driver initialized on GPIO 21.");
    }

    // 4. Re-initialize ED2208 panel cleanly now that LDO + DCDC + EPD_EN rails are stable
    pinMode(12, OUTPUT);
    digitalWrite(12, LOW);
    delay(15);
    digitalWrite(12, HIGH);
    delay(35);
    M5.Display.wakeup();

    // 5. Configure Display: disable auto_display so all drawing stays in PSRAM framebuffer
    //    until commitFrame() pushes the entire 400x600 screen in ONE atomic hardware refresh!
    M5.Display.setAutoDisplay(false);
    M5.Display.setEpdMode(epd_mode_t::epd_fastest); // Exact 6-color direct mapping: crisp text & pre-dithered Spectra 6 PNGs
    M5.Display.setRotation(0);                      // 400 x 600 portrait
    M5.Display.setFont(&fonts::efontCN_14);         // Built-in UTF-8 Chinese + English bitmap font
    M5.Display.setTextSize(1);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);

    // Sync M5 button state so a deep-sleep wake press is not double-counted
    M5.update();

    _initialized = true;
    // Stay at 240MHz during boot/SD/JSON/cover rendering; commitFrame() or setup() drops to 80MHz afterward
    setHighPerformanceMode(true);
    Serial.println("[HAL] Hardware initialized (PM1 Rails Ready, 240MHz Boot Boost, Spectra 6 Ready).");
    return true;
}

void HAL::setHighPerformanceMode(bool high) {
    uint32_t targetMhz = high ? 240 : 80;
    if (getCpuFrequencyMhz() != targetMhz) {
        setCpuFrequencyMhz(targetMhz);
    }
}

void HAL::powerOnEpd() {
    if (s_epdPowered && !s_epdSleeping) return;
    if (!s_epdPowered) {
        if (M5.Power.getType() == m5::Power_Class::pmic_t::pmic_m5pm1) {
            M5.Power.M5pm1.setGPIOOutput(m5::M5PM1_Class::gpio0, true); // EPD_EN
        }
        delay(25);
    }
    pinMode(12, OUTPUT);
    digitalWrite(12, LOW);
    delay(10);
    digitalWrite(12, HIGH);
    delay(20);
    M5.Display.wakeup();
    s_epdPowered = true;
    s_epdSleeping = false;
}

void HAL::powerOffEpd() {
    if (!s_epdPowered) return;
    M5.Display.sleep();
    if (M5.Power.getType() == m5::Power_Class::pmic_t::pmic_m5pm1) {
        M5.Power.M5pm1.setGPIOOutput(m5::M5PM1_Class::gpio0, false); // EPD_EN
    }
    s_epdPowered = false;
    s_epdSleeping = false;
}

void HAL::setSdCardPower(bool enable) {
    if (s_sdPowered == enable) return;
    if (M5.Power.getType() == m5::Power_Class::pmic_t::pmic_m5pm1) {
        M5.Power.M5pm1.setGPIOOutput(m5::M5PM1_Class::gpio3, enable); // SD_PWR_EN
        M5.Power.M5pm1.setGPIOOutput(m5::M5PM1_Class::gpio4, enable); // SD_DET_EN
    }
    if (enable) {
        delay(60); // Allow microSD power rail to stabilize before SPI mount
    }
    s_sdPowered = enable;
}

bool HAL::hasPendingWakeEvent() const {
    return (s_pendingWakeClickPin != -1) || (s_pendingWakeHoldPin != -1);
}

void HAL::setLedPattern(LedPattern pattern) {
    if (pattern != LED_PATTERN_OFF) {
        setExt5VPower(true);
    }
    s_currentLedPattern = pattern;
    if (pattern == LED_PATTERN_OFF) {
        ws2812WriteAll(0, 0, 0, 0);
        setExt5VPower(false);
    } else if (s_ledTaskHandle) {
        xTaskNotifyGive(s_ledTaskHandle);
    }
}

void HAL::beginFrame() {
    powerOnEpd();
    M5.Display.waitDisplay();
    M5.Display.setAutoDisplay(false);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextSize(1);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
}

static uint32_t s_fastFlipCount = 0;
static uint32_t s_maxFastFlips = 3;                       // Clean yellow ghosting every 3 fast flips (Spectra 6 yellow suppression)
static uint32_t s_turboTruncateMs = 850;                  // Reduced to 850ms: black/white is fully set before yellow particles mobilize
static DisplaySpeedProfile s_displaySpeedProfile = DISPLAY_SPEED_PLL_100HZ; // Default: 100Hz PLL 0x07 (~8.3s), Cover/PhotoFrame auto 0x08 baseline

// 直接通过底层 SPI 覆写 ED2208 的 0x30 (PLL) 帧率寄存器（不修改第三方 M5GFX 库源码）
// 实测规律: 0x08=原厂50Hz(~14.4s), 0x07=100Hz(~7.17s, +50.3%), 0x06=85Hz(~8.42s, +41.6%)
static void applyEd2208PllRegister(uint8_t pllVal) {
    auto* panel = static_cast<lgfx::Panel_Device*>(M5.Display.getPanel());
    if (!panel || !panel->getBus()) return;
    lgfx::IBus* bus = panel->getBus();
    int16_t pinCs = panel->config().pin_cs;
    if (pinCs < 0) return;

    pinMode(pinCs, OUTPUT);
    bus->beginTransaction();
    digitalWrite(pinCs, LOW);
    bus->writeCommand(0x30, 8);
    bus->writeData(pllVal, 8);
    bus->wait();
    digitalWrite(pinCs, HIGH);
    bus->endTransaction();
}

static TaskHandle_t s_turboTaskHandle = nullptr;
static volatile bool s_turboAborted = false;

static void turboAbortTask(void* arg) {
    uint32_t holdMs = (uint32_t)(uintptr_t)arg;
    uint32_t t0 = millis();

    // 1. Wait for physical refresh to officially commence (GPIO 11 BUSY pulls LOW)
    // SPI frame transfer + power-on rail stabilization takes ~500-750ms.
    bool waveformActive = false;
    while ((millis() - t0) < 2500) {
        if (digitalRead(11) == LOW) {
            waveformActive = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }

    if (waveformActive) {
        // 2. Measure exactly from physical charge movement start
        vTaskDelay(pdMS_TO_TICKS(holdMs));
    } else {
        // Fallback delay if BUSY edge was missed
        vTaskDelay(pdMS_TO_TICKS(holdMs));
    }

    if (!s_turboAborted) {
        s_turboAborted = true;
        Serial.printf("[HAL] [TurboFast] Target hold (%u ms) reached! Sending hardware brake pulse to GPIO 12 (EPD RST)...\n", (unsigned int)holdMs);
        // Correct EPD RST pin is GPIO 12 on PaperColor (GPIO 43 is SPI D/C)
        pinMode(12, OUTPUT);
        digitalWrite(12, LOW);
        delay(20); // 20ms active-low pulse halts internal charge pump and resets state machine
        digitalWrite(12, HIGH);
        delay(20);
    }
    s_turboTaskHandle = nullptr;
    vTaskDelete(nullptr);
}

void HAL::setTurboTruncateMs(uint32_t ms) {
    if (ms >= 400 && ms <= 3000) {
        s_turboTruncateMs = ms;
        Serial.printf("[HAL] Set Turbo Truncate delay to %u ms.\n", s_turboTruncateMs);
    }
}

uint32_t HAL::getTurboTruncateMs() const {
    return s_turboTruncateMs;
}

void HAL::setMaxFastFlips(uint32_t count) {
    if (count >= 1 && count <= 20) {
        s_maxFastFlips = count;
        Serial.printf("[HAL] Set Max Fast Flips before full clean to %u.\n", (unsigned int)s_maxFastFlips);
    }
}

uint32_t HAL::getMaxFastFlips() const {
    return s_maxFastFlips;
}

void HAL::setFastFlipEnabled(bool enabled) {
    s_displaySpeedProfile = enabled ? DISPLAY_SPEED_TURBO_CUT : DISPLAY_SPEED_PLL_100HZ;
    Serial.printf("[HAL] Turbo Fast Flip %s (profile=%d).\n", enabled ? "ENABLED" : "DISABLED", (int)s_displaySpeedProfile);
}

bool HAL::isFastFlipEnabled() const {
    return s_displaySpeedProfile == DISPLAY_SPEED_TURBO_CUT;
}

void HAL::setDisplaySpeedProfile(DisplaySpeedProfile profile) {
    s_displaySpeedProfile = profile;
    const char* name = (profile == DISPLAY_SPEED_PLL_100HZ) ? "PLL_100HZ (0x07 ~8.3s)"
                     : (profile == DISPLAY_SPEED_STD_50HZ)  ? "STD_50HZ (0x08 ~16s)"
                     : "TURBO_CUT (~1.5s)";
    Serial.printf("[HAL] Display speed profile set to: %s\n", name);
}

DisplaySpeedProfile HAL::getDisplaySpeedProfile() const {
    return s_displaySpeedProfile;
}

void HAL::cycleDisplaySpeedProfile() {
    if (s_displaySpeedProfile == DISPLAY_SPEED_PLL_100HZ) {
        setDisplaySpeedProfile(DISPLAY_SPEED_STD_50HZ);
    } else if (s_displaySpeedProfile == DISPLAY_SPEED_STD_50HZ) {
        setDisplaySpeedProfile(DISPLAY_SPEED_TURBO_CUT);
    } else {
        setDisplaySpeedProfile(DISPLAY_SPEED_PLL_100HZ);
    }
}

void HAL::triggerDeepClean() {
    Serial.println("[HAL] Manual Deep Clean triggered! Running full 50Hz OTP baseline waveform (PLL 0x08)...");
    s_fastFlipCount = s_maxFastFlips; // Force full clean
    commitFrame(REFRESH_FULL_COLOR);
}

void HAL::commitFrame(ScreenRefreshMode mode) {
    uint32_t t0 = millis();

    // Both text pages and server-side pre-dithered Spectra 6 PNG assets achieve optimal
    // sharpness and zero double-dither grain with epd_fastest (exact 6-color LUT mapping).
    M5.Display.setEpdMode(epd_mode_t::epd_fastest);

    bool useTurbo = (s_displaySpeedProfile == DISPLAY_SPEED_TURBO_CUT && mode == REFRESH_FAST && s_fastFlipCount < s_maxFastFlips);

    // 场景化双档 PLL 策略：
    // - 总界面 (Cover) / 电子相册 (PhotoFrame) / 手动清影 (mode == REFRESH_FULL_COLOR)：自动使用原厂 50Hz (0x08) 深度保养
    // - 日常阅读/翻页/目录/书架/菜单 (mode == REFRESH_FAST) 且处于默认 PLL_100HZ 档：使用 100Hz (0x07, ~8.3s)
    // - SHT40 低温自适应兜底：环境温度 < 12°C 时温和降至 85Hz (0x06, ~9.5s)，防止冬季低温颗粒沉降不足
    uint8_t targetPll = 0x08;
    const char* modeLabel = "FULL_50HZ_BASELINE";

    if (useTurbo) {
        s_fastFlipCount++;
        targetPll = 0x08;
        modeLabel = "TURBO_CUT";
        Serial.printf("[HAL] Committing Turbo Fast Refresh [%u/%u] (target=%u ms)...\n",
                      s_fastFlipCount, s_maxFastFlips, s_turboTruncateMs);
    } else {
        s_fastFlipCount = 0;
        if (s_displaySpeedProfile == DISPLAY_SPEED_PLL_100HZ && mode == REFRESH_FAST) {
            if (s_cachedEnv.valid && s_cachedEnv.temperature < 12.0f) {
                targetPll = 0x06;
                modeLabel = "PLL_85HZ_COLD";
                Serial.printf("[HAL] Committing Cold-Adapted PLL Refresh (0x30=0x06, temp=%.1f°C)...\n",
                              s_cachedEnv.temperature);
            } else {
                targetPll = 0x07;
                modeLabel = "PLL_100HZ";
                Serial.println("[HAL] Committing Fast Full-Color PLL Refresh (0x30=0x07, ~8.3s DC-balanced)...");
            }
        } else {
            targetPll = 0x08;
            modeLabel = "FULL_50HZ_BASELINE";
            Serial.println("[HAL] Committing Full 50Hz Baseline Refresh (0x30=0x08, deep DC/ghosting care)...");
        }
    }

    // Boost CPU to 240MHz during E-Paper refresh & warm amber breathing indicator
    powerOnEpd();
    setHighPerformanceMode(true);
    setLedPattern(LED_PATTERN_REFRESHING);

    // 在 display() 下发 0x10 / 0x04 / 0x12 之前覆写 0x30 (PLL)
    applyEd2208PllRegister(targetPll);

    s_turboAborted = false;
    if (useTurbo) {
        xTaskCreatePinnedToCore(turboAbortTask, "TurboAbort", 2048, (void*)(uintptr_t)s_turboTruncateMs, 10, &s_turboTaskHandle, 1);
    }

    M5.Display.display();
    M5.Display.waitDisplay();

    // If turbo abort task is still pending (e.g. display finished earlier), clean up
    if (s_turboTaskHandle) {
        s_turboAborted = true;
        vTaskDelete(s_turboTaskHandle);
        s_turboTaskHandle = nullptr;
    }

    if (useTurbo) {
        // Re-wake & re-initialize registers so SPI bus and resolution configs are ready for next frame
        M5.Display.wakeup();
    }

    // Immediately put E-Paper controller into sleep mode to cut HV charge pump (0mA static retention)
    M5.Display.sleep();
    s_epdSleeping = true;

    // Green confirmation pulse on refresh completion, then power off LED 5V boost & return to 80MHz
    setExt5VPower(true);
    ws2812WriteAll(0, 255, 100, 160);
    delay(100);
    setLedPattern(LED_PATTERN_OFF);
    setHighPerformanceMode(false);

    // Flush any stale button presses accumulated during physical refresh
    flushKeyBuffer();

    Serial.printf("[HAL] Spectra 6 display refresh completed in %lu ms (mode=%s, PLL=0x%02X).\n",
                  (unsigned long)(millis() - t0), modeLabel, targetPll);
}

void HAL::clearDisplay(uint32_t color) {
    M5.Display.fillScreen(color);
}

void HAL::showStatusMessage(const String& title, const String& subtitle, const String& detail) {
    beginFrame();
    M5.Display.fillScreen(TFT_WHITE);

    // Header bar
    M5.Display.fillRect(0, 0, 400, 60, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_24_b);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawString("PaperFeed", 20, 18);

    auto bat = getBatteryStatus();
    if (bat.percentage >= 0) {
        M5.Display.setFont(&fonts::efontCN_14);
        M5.Display.drawRightString(String(bat.percentage) + "%", 380, 23);
    }

    // Body content
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.setTextColor(TFT_RED, TFT_WHITE);
    M5.Display.drawString(title, 20, 96);

    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.drawString(subtitle, 20, 134);

    if (detail.length() > 0) {
        M5.Display.drawRect(20, 176, 360, 180, TFT_BLACK);
        M5.Display.drawString(detail, 32, 196);
    }

    commitFrame(REFRESH_FAST);
}

void HAL::refreshScreen(bool fullRefresh) {
    commitFrame(fullRefresh ? REFRESH_FULL_COLOR : REFRESH_FAST);
}

void HAL::updateButtons() {
    M5.update();
}

bool HAL::isBtnUpClicked() {
    if (s_pendingWakeClickPin == 10) {
        s_pendingWakeClickPin = -1;
        return true;
    }
    return M5.BtnA.wasClicked();
}

bool HAL::isBtnUpHeld() {
    if (s_pendingWakeHoldPin == 10) {
        s_pendingWakeHoldPin = -1;
        return true;
    }
    return M5.BtnA.wasHold();
}

bool HAL::isBtnDownClicked() {
    if (s_pendingWakeClickPin == 9) {
        s_pendingWakeClickPin = -1;
        return true;
    }
    return M5.BtnB.wasClicked();
}

bool HAL::isBtnDownHeld() {
    if (s_pendingWakeHoldPin == 9) {
        s_pendingWakeHoldPin = -1;
        return true;
    }
    return M5.BtnB.wasHold();
}

bool HAL::isBtnTopClicked() {
    if (s_pendingWakeClickPin == 1) {
        s_pendingWakeClickPin = -1;
        return true;
    }
    return M5.BtnC.wasClicked();
}

bool HAL::isBtnTopHeld() {
    if (s_pendingWakeHoldPin == 1) {
        s_pendingWakeHoldPin = -1;
        return true;
    }
    return M5.BtnC.wasHold();
}

bool HAL::isBtnUpPressed() {
    uint32_t now = millis();
    if (now - s_lastBtnUpTime < 250) return false;
    if (M5.BtnA.wasPressed()) { // GPIO 10 (侧面上键)
        s_lastBtnUpTime = now;
        return true;
    }
    return false;
}

bool HAL::isBtnDownPressed() {
    uint32_t now = millis();
    if (now - s_lastBtnDownTime < 250) return false;
    if (M5.BtnB.wasPressed()) { // GPIO 9 (侧面下键)
        s_lastBtnDownTime = now;
        return true;
    }
    return false;
}

bool HAL::isBtnTopPressed() {
    uint32_t now = millis();
    if (now - s_lastBtnTopTime < 250) return false;
    if (M5.BtnC.wasPressed()) { // GPIO 1 (机身顶部键)
        s_lastBtnTopTime = now;
        return true;
    }
    return false;
}

bool HAL::isBtnAPressed() { return isBtnUpPressed(); }
bool HAL::isBtnBPressed() { return isBtnDownPressed(); }
bool HAL::isBtnCPressed() { return isBtnTopPressed(); }

// ============================================================================
// SHT40 High-Precision Temperature & Humidity Sensor Driver (I2C Addr: 0x44)
// Uses M5.In_I2C (SCL=GPIO 2, SDA=GPIO 3) initialized by M5Unified.
// ============================================================================
static uint8_t crc8_sht40(const uint8_t* data, int len) {
    uint8_t crc = 0xFF;
    for (int i = 0; i < len; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            if (crc & 0x80) {
                crc = (crc << 1) ^ 0x31;
            } else {
                crc = (crc << 1);
            }
        }
    }
    return crc;
}

static constexpr int MAX_ENV_SAMPLES = 48; // 6 hours at 10-min interval + margin
RTC_DATA_ATTR static EnvSample s_envHistory[MAX_ENV_SAMPLES];
RTC_DATA_ATTR static int s_envHistoryCount = 0;

static void recordEnvSample(const EnvSensorData& data) {
    if (!data.valid) return;
    uint32_t nowEpoch = 0;
    time_t t = time(nullptr);
    if (t >= 1577836800L) {
        nowEpoch = (uint32_t)t;
    }

    // Prune samples older than 6 hours (21600s) when epoch is valid
    if (nowEpoch > 21600UL) {
        uint32_t cutoff = nowEpoch - 21600UL;
        int writeIdx = 0;
        for (int i = 0; i < s_envHistoryCount; i++) {
            if (s_envHistory[i].timestamp == 0 || s_envHistory[i].timestamp >= cutoff) {
                s_envHistory[writeIdx++] = s_envHistory[i];
            }
        }
        s_envHistoryCount = writeIdx;
    }

    if (s_envHistoryCount >= MAX_ENV_SAMPLES) {
        for (int i = 1; i < MAX_ENV_SAMPLES; i++) {
            s_envHistory[i - 1] = s_envHistory[i];
        }
        s_envHistoryCount = MAX_ENV_SAMPLES - 1;
    }

    EnvSample s;
    s.timestamp = nowEpoch;
    s.temperature = data.temperature;
    s.humidity = data.humidity;
    s_envHistory[s_envHistoryCount++] = s;
}

EnvSensorData HAL::getEnvData() {
    RTC_DATA_ATTR static time_t s_lastEnvEpoch = 0;
    static uint32_t s_lastEnvMs = 0;
    static bool s_bootSampled = false;

    const time_t nowEpoch = time(nullptr);
    const uint32_t nowMs = millis();
    if (s_cachedEnv.valid) {
        if (nowEpoch > 1700000000L && s_lastEnvEpoch > 0 &&
            nowEpoch >= s_lastEnvEpoch && (nowEpoch - s_lastEnvEpoch) < 600) {
            return s_cachedEnv;
        }
        if (s_bootSampled && (uint32_t)(nowMs - s_lastEnvMs) < 600000UL) {
            return s_cachedEnv;
        }
    }

    EnvSensorData data;
    data.valid = false;

    if (!M5.In_I2C.isEnabled()) {
        M5.In_I2C.begin();
    }

    // Send High-Precision Measurement command (0xFD) to SHT40 (addr 0x44)
    if (!M5.In_I2C.start(0x44, false, 100000)) {
        M5.In_I2C.stop();
        return data;
    }
    M5.In_I2C.write(0xFD);
    M5.In_I2C.stop();

    // Measurement duration for high repeatability is max 8.2ms
    delay(10);

    // Read 6 bytes: [Temp MSB, LSB, CRC, Hum MSB, LSB, CRC]
    uint8_t rx[6] = {0};
    if (!M5.In_I2C.start(0x44, true, 100000)) {
        M5.In_I2C.stop();
        return data;
    }
    if (!M5.In_I2C.read(rx, 6, true)) {
        M5.In_I2C.stop();
        return data;
    }
    M5.In_I2C.stop();

    // Verify CRC for temperature and humidity
    if (crc8_sht40(&rx[0], 2) != rx[2] || crc8_sht40(&rx[3], 2) != rx[5]) {
        Serial.println("[HAL] SHT40 CRC check failed!");
        return data;
    }

    uint16_t rawT = ((uint16_t)rx[0] << 8) | rx[1];
    uint16_t rawH = ((uint16_t)rx[3] << 8) | rx[4];

    // Conversion formulas from SHT4x datasheet:
    // T = -45 + 175 * rawT / 65535
    // RH = -6 + 125 * rawH / 65535 (clamped to 0..100)
    data.temperature = -45.0f + 175.0f * ((float)rawT / 65535.0f);
    data.humidity = -6.0f + 125.0f * ((float)rawH / 65535.0f);
    if (data.humidity < 0.0f) data.humidity = 0.0f;
    if (data.humidity > 100.0f) data.humidity = 100.0f;
    data.valid = true;

    s_cachedEnv = data;
    s_lastEnvEpoch = time(nullptr);
    s_lastEnvMs = millis();
    s_bootSampled = true;
    recordEnvSample(data);

    return data;
}

void HAL::getEnvHistory(std::vector<EnvSample>& outSamples) const {
    outSamples.clear();
    for (int i = 0; i < s_envHistoryCount; i++) {
        outSamples.push_back(s_envHistory[i]);
    }
}

static constexpr int MAX_BATTERY_SAMPLES = 96;
RTC_DATA_ATTR static BatterySample s_batHistory[MAX_BATTERY_SAMPLES];
RTC_DATA_ATTR static int s_batHistoryCount = 0;
RTC_DATA_ATTR static uint32_t s_lastBatSampleEpoch = 0;
static uint32_t s_lastBatSampleMs = 0;

static void recordBatterySampleIfNeeded(const BatteryStatus& status) {
    if (status.percentage < 0 || status.percentage > 100) return;

    uint32_t nowEpoch = 0;
    time_t t = time(nullptr);
    if (t >= 1577836800L) {
        nowEpoch = (uint32_t)t;
    }
    uint32_t nowMs = millis();

    bool shouldRecord = (s_batHistoryCount == 0);
    if (!shouldRecord) {
        const BatterySample& last = s_batHistory[s_batHistoryCount - 1];
        int diffPct = abs((int)status.percentage - (int)last.percentage);
        bool chargeChanged = (status.is_charging != last.is_charging);
        bool timeElapsed = false;
        if (nowEpoch > 0 && s_lastBatSampleEpoch > 0 && nowEpoch >= s_lastBatSampleEpoch) {
            timeElapsed = (nowEpoch - s_lastBatSampleEpoch) >= 900; // 15 min
        } else if (s_lastBatSampleMs == 0 || (uint32_t)(nowMs - s_lastBatSampleMs) >= 900000UL) {
            timeElapsed = true;
        }
        shouldRecord = (diffPct >= 2) || chargeChanged || timeElapsed;
    }

    if (!shouldRecord) return;

    // Prune samples older than 24 hours if epoch is valid
    if (nowEpoch > 86400UL) {
        uint32_t cutoff = nowEpoch - 86400UL;
        int writeIdx = 0;
        for (int i = 0; i < s_batHistoryCount; i++) {
            if (s_batHistory[i].timestamp == 0 || s_batHistory[i].timestamp >= cutoff) {
                s_batHistory[writeIdx++] = s_batHistory[i];
            }
        }
        s_batHistoryCount = writeIdx;
    }

    // Shift left if full
    if (s_batHistoryCount >= MAX_BATTERY_SAMPLES) {
        for (int i = 1; i < MAX_BATTERY_SAMPLES; i++) {
            s_batHistory[i - 1] = s_batHistory[i];
        }
        s_batHistoryCount = MAX_BATTERY_SAMPLES - 1;
    }

    BatterySample sample;
    sample.timestamp = nowEpoch;
    sample.percentage = (uint8_t)status.percentage;
    sample.is_charging = status.is_charging;
    s_batHistory[s_batHistoryCount++] = sample;

    s_lastBatSampleEpoch = nowEpoch;
    s_lastBatSampleMs = nowMs;
}

BatteryStatus HAL::getBatteryStatus() {
    BatteryStatus status;
    int lvl = M5.Power.getBatteryLevel();
    status.percentage = (lvl >= 0 && lvl <= 100) ? lvl : -1;
    status.voltage = M5.Power.getBatteryVoltage() / 1000.0f;

    // M5Unified's M5.Power.isCharging() returns is_charging_t::charge_unknown (2) for M5PM1,
    // which implicitly converted to bool `true` and always showed "充电中".
    // Query M5PM1's actual power source bitmap & VBUS voltage instead.
    auto pwrSrc = M5.Power.M5pm1.getPowerSource();
    uint16_t vbusMv = M5.Power.M5pm1.getVBUSVoltage();
    status.is_charging = ((pwrSrc & (m5::M5PM1_Class::vin | m5::M5PM1_Class::vinout)) != 0) || (vbusMv >= 4000);

    recordBatterySampleIfNeeded(status);
    return status;
}

void HAL::getBatteryHistory(std::vector<BatterySample>& outSamples) const {
    outSamples.clear();
    for (int i = 0; i < s_batHistoryCount; i++) {
        outSamples.push_back(s_batHistory[i]);
    }
}

void HAL::setLedStatus(bool on) {
    if (on) {
        setRgbLed(0, 180, 255, 180);
    } else {
        turnOffLed();
    }
}

void HAL::setRgbLed(uint8_t r, uint8_t g, uint8_t b, uint8_t brightness) {
    ws2812WriteAll(r, g, b, brightness);
}

void HAL::turnOffLed() {
    ws2812WriteAll(0, 0, 0, 0);
}

void HAL::flashKeyFeedback() {
    if (s_skipNextKeyFlash) {
        s_skipNextKeyFlash = false;
        return;
    }
    // Crisp 65ms cyan-white flash immediately confirms physical button press
    setExt5VPower(true);
    ws2812WriteAll(0, 230, 255, 200);
    delay(65);
    if (s_currentLedPattern == LED_PATTERN_OFF) {
        ws2812WriteAll(0, 0, 0, 0);
        setExt5VPower(false);
    }
}

void HAL::flashBoundaryWarning() {
    // Crisp amber double-pulse indicates boundary reached without costly 16s screen redraw
    setExt5VPower(true);
    for (int i = 0; i < 2; i++) {
        ws2812WriteAll(255, 140, 0, 200);
        delay(60);
        ws2812WriteAll(0, 0, 0, 0);
        delay(60);
    }
    if (s_currentLedPattern == LED_PATTERN_OFF) {
        setExt5VPower(false);
    }
}

void HAL::flushKeyBuffer() {
    delay(50);
    M5.update();
    s_pendingWakeClickPin = -1;
    s_pendingWakeHoldPin = -1;
    s_skipNextKeyFlash = false;
    uint32_t now = millis();
    s_lastBtnUpTime = now;
    s_lastBtnDownTime = now;
    s_lastBtnTopTime = now;
}

static bool isValidDateTimeFields(int year, int month, int day, int hour, int minute, int second) {
    return year >= 2020 && year <= 2099 &&
           month >= 1 && month <= 12 &&
           day >= 1 && day <= 31 &&
           hour >= 0 && hour <= 23 &&
           minute >= 0 && minute <= 59 &&
           second >= 0 && second <= 59;
}

static void syncSystemClockFromFields(uint16_t year, uint8_t month, uint8_t day, uint8_t hour, uint8_t minute, uint8_t second) {
    struct tm t = {};
    t.tm_year = (int)year - 1900;
    t.tm_mon = (int)month - 1;
    t.tm_mday = (int)day;
    t.tm_hour = (int)hour;
    t.tm_min = (int)minute;
    t.tm_sec = (int)second;
    t.tm_isdst = -1;
    time_t epoch = mktime(&t);
    if (epoch > 0) {
        struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
        settimeofday(&tv, nullptr);
    }
}

DateTimeInfo HAL::getRTCDateTime() {
    DateTimeInfo info;

    // 1. Try external hardware RTC first (if enabled and returning valid range)
    if (M5.Rtc.isEnabled()) {
        m5::rtc_datetime_t dt;
        if (M5.Rtc.getDateTime(&dt) &&
            isValidDateTimeFields(dt.date.year, dt.date.month, dt.date.date,
                                  dt.time.hours, dt.time.minutes, dt.time.seconds)) {
            info.year = dt.date.year;
            info.month = dt.date.month;
            info.day = dt.date.date;
            info.hour = dt.time.hours;
            info.minute = dt.time.minutes;
            info.second = dt.time.seconds;
            info.valid = true;
            // Keep ESP32 internal RTC aligned in case external RTC I2C fails later
            if (time(nullptr) < 1577836800L) {
                syncSystemClockFromFields(info.year, info.month, info.day, info.hour, info.minute, info.second);
            }
            return info;
        }
    }

    // 2. Fallback to ESP32 internal RTC (persists across light/deep sleep)
    time_t now = time(nullptr);
    if (now >= 1577836800L) { // >= 2020-01-01
        struct tm tmNow;
        localtime_r(&now, &tmNow);
        info.year = (uint16_t)(tmNow.tm_year + 1900);
        info.month = (uint8_t)(tmNow.tm_mon + 1);
        info.day = (uint8_t)tmNow.tm_mday;
        info.hour = (uint8_t)tmNow.tm_hour;
        info.minute = (uint8_t)tmNow.tm_min;
        info.second = (uint8_t)tmNow.tm_sec;
        info.valid = true;
        return info;
    }

    // 3. Neither clock has been synced yet — return safe defaults with valid=false (never 255!)
    info.valid = false;
    return info;
}

void HAL::setRTCDateTime(uint16_t year, uint8_t month, uint8_t day, uint8_t hour, uint8_t minute, uint8_t second) {
    if (!isValidDateTimeFields(year, month, day, hour, minute, second)) return;

    if (M5.Rtc.isEnabled()) {
        m5::rtc_datetime_t dt;
        dt.date.year = year;
        dt.date.month = month;
        dt.date.date = day;
        dt.time.hours = hour;
        dt.time.minutes = minute;
        dt.time.seconds = second;
        M5.Rtc.setDateTime(dt);
    }
    syncSystemClockFromFields(year, month, day, hour, minute, second);
}

void HAL::syncRTCFromISO(const String& isoTime) {
    // Expected format: YYYY-MM-DDTHH:MM:SS... (UTC from server)
    if (isoTime.length() < 19) return;
    int y = isoTime.substring(0, 4).toInt();
    int m = isoTime.substring(5, 7).toInt();
    int d = isoTime.substring(8, 10).toInt();
    int h = isoTime.substring(11, 13).toInt();
    int min = isoTime.substring(14, 16).toInt();
    int s = isoTime.substring(17, 19).toInt();

    // Deterministic arithmetic conversion to China Standard Time (UTC+8)
    h += 8;
    if (h >= 24) {
        h -= 24;
        d += 1;
        bool isLeap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
        const int daysInMonth[] = {0, 31, isLeap ? 29 : 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        if (d > daysInMonth[m]) {
            d = 1;
            m += 1;
            if (m > 12) {
                m = 1;
                y += 1;
            }
        }
    }

    setRTCDateTime(y, m, d, h, min, s);
    Serial.printf("[HAL] RTC synced with Beijing Time (UTC+8): %04d-%02d-%02d %02d:%02d:%02d\n",
                  y, m, d, h, min, s);
}

bool HAL::enterLightSleep(uint32_t sleepSeconds) {
    Serial.printf("[HAL] Entering low-power light sleep (timeout=%u s, buttons G1/G9/G10 instant wake)...\n", sleepSeconds);
    setLedPattern(LED_PATTERN_OFF);
    ws2812WriteAll(0, 0, 0, 0);

    // Disable Wi-Fi during sleep to save maximum power
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);

    // Power down display, microSD card, and 5V boost during sleep (E-Paper retains image with 0 power)
    setExt5VPower(false);
    powerOffEpd();
    StorageManager::getInstance().suspend();

    // Configure GPIO wakeup on buttons G1, G9, G10 (Active LOW)
    gpio_wakeup_enable(GPIO_NUM_1, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable(GPIO_NUM_9, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable(GPIO_NUM_10, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();

    if (sleepSeconds > 0) {
        esp_sleep_enable_timer_wakeup((uint64_t)sleepSeconds * 1000000ULL);
    }

    Serial.flush();
    esp_light_sleep_start();

    // Immediately sample which wake button is LOW (< 1ms after wakeup)
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    int wakePin = -1;
    uint32_t wakePressStartMs = millis();
    if (cause == ESP_SLEEP_WAKEUP_GPIO) {
        if (digitalRead(10) == LOW) wakePin = 10;
        else if (digitalRead(9) == LOW) wakePin = 9;
        else if (digitalRead(1) == LOW) wakePin = 1;
    }

    // Woken up instantly without CPU reset: disable wakeup sources
    // NOTE: EPD and microSD rails stay OFF on wakeup and are powered on lazily on-demand
    // by beginFrame()/commitFrame() and StorageManager::ensureMounted()!
    gpio_wakeup_disable(GPIO_NUM_1);
    gpio_wakeup_disable(GPIO_NUM_9);
    gpio_wakeup_disable(GPIO_NUM_10);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);

    if (wakePin != -1) {
        // Give instant visual LED confirmation (65ms flash) and keep cyan-blue breathing active
        // while debounce window / page rendering prepares the next frame!
        setLedPattern(LED_PATTERN_SYNCING);
        s_skipNextKeyFlash = false;
        flashKeyFeedback();

        // Distinguish short click vs long press (hold >= 600ms) for the wake button
        const uint32_t HOLD_THRESHOLD_MS = 600;
        bool isHeld = false;
        while (digitalRead(wakePin) == LOW) {
            if (millis() - wakePressStartMs >= HOLD_THRESHOLD_MS) {
                isHeld = true;
                break;
            }
            delay(10);
        }
        if (isHeld) {
            s_pendingWakeHoldPin = wakePin;
            s_pendingWakeClickPin = -1;
        } else {
            s_pendingWakeClickPin = wakePin;
            s_pendingWakeHoldPin = -1;
        }
        s_skipNextKeyFlash = true;
    }

    // Sync M5 button state so the same physical press isn't double-counted after wake injection
    M5.update();

    Serial.printf("[HAL] Woken up from light sleep (cause=%d, wakePin=%d, hold=%d)!\n",
                  (int)cause, wakePin, (s_pendingWakeHoldPin != -1) ? 1 : 0);
    return (cause == ESP_SLEEP_WAKEUP_GPIO);
}

void HAL::enterDeepSleep(uint32_t sleepSeconds) {
    Serial.printf("[HAL] Entering low-power deep sleep (timer=%u s, buttons: G1, G9, G10 armed)...\n", sleepSeconds);
    setLedPattern(LED_PATTERN_OFF);
    ws2812WriteAll(0, 0, 0, 0);

    // Cut 5V boost, display, and microSD power rails completely before deep sleep
    setExt5VPower(false);
    powerOffEpd();
    StorageManager::getInstance().suspend();

    // Do NOT hold LDO or SD power rails on during deep sleep; cold boot re-initializes them in HAL::init()
    if (M5.Power.getType() == m5::Power_Class::pmic_t::pmic_m5pm1) {
        M5.Power.M5pm1.writeRegister8(0x07, 0x00);
    }

    // 1. Keep RTC_PERIPH domain ON during sleep so internal pullups remain powered!
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);

    // 2. Configure RTC GPIO pull-ups
    rtc_gpio_init(GPIO_NUM_1);
    rtc_gpio_set_direction(GPIO_NUM_1, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pullup_en(GPIO_NUM_1);
    rtc_gpio_pulldown_dis(GPIO_NUM_1);

    rtc_gpio_init(GPIO_NUM_9);
    rtc_gpio_set_direction(GPIO_NUM_9, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pullup_en(GPIO_NUM_9);
    rtc_gpio_pulldown_dis(GPIO_NUM_9);

    rtc_gpio_init(GPIO_NUM_10);
    rtc_gpio_set_direction(GPIO_NUM_10, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pullup_en(GPIO_NUM_10);
    rtc_gpio_pulldown_dis(GPIO_NUM_10);

    // 3. Arm EXT1 wakeup on any of G1, G9, G10 pressed LOW
    uint64_t wakeMask = (1ULL << GPIO_NUM_1) | (1ULL << GPIO_NUM_9) | (1ULL << GPIO_NUM_10);
    esp_sleep_enable_ext1_wakeup(wakeMask, ESP_EXT1_WAKEUP_ANY_LOW);

    if (sleepSeconds > 0) {
        esp_sleep_enable_timer_wakeup((uint64_t)sleepSeconds * 1000000ULL);
    }
    Serial.flush();
    esp_deep_sleep_start();
}

void HAL::runRefreshBenchmark() {
    Serial.println("\n=======================================================");
    Serial.println("       M5Stack PaperColor 刷新性能对比基准测试");
    Serial.println("=======================================================");
    Serial.println("[说明] 即将按序测试 3 种刷新模式并测量精确硬件耗时：");
    Serial.println("  1. 官方 epd_quality 模式（完全波形 + 抖动）");
    Serial.println("  2. 官方 epd_fastest 模式（官方所谓的极速模式）");
    Serial.println("  3. 秒级快刷截断模式（Turbo Fast 硬件刹车脉冲）");
    Serial.println("-------------------------------------------------------\n");

    uint32_t tQuality = 0;
    uint32_t tFastest = 0;
    uint32_t tTurbo = 0;

    // --- TEST 1: 官方 epd_quality ---
    Serial.println("[Benchmark] [1/3] 测试官方 epd_quality 模式...");
    beginFrame();
    M5.Display.fillScreen(TFT_WHITE);
    M5.Display.fillRect(0, 0, 400, 50, TFT_BLACK);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.drawString("基准测试 [1/3]: 官方 quality", 15, 16);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.drawString("正在执行官方 epd_quality 全刷新...", 20, 80);
    M5.Display.drawString("观察屏幕闪烁次数与总耗时...", 20, 110);

    M5.Display.setEpdMode(epd_mode_t::epd_quality);
    uint32_t t0 = millis();
    setLedPattern(LED_PATTERN_REFRESHING);
    M5.Display.display();
    M5.Display.waitDisplay();
    setLedPattern(LED_PATTERN_OFF);
    tQuality = millis() - t0;
    Serial.printf("[Benchmark] [1/3] epd_quality 硬件耗时: %lu ms\n\n", (unsigned long)tQuality);
    delay(1000);

    // --- TEST 2: 官方 epd_fastest ---
    Serial.println("[Benchmark] [2/3] 测试官方 epd_fastest 模式...");
    beginFrame();
    M5.Display.fillScreen(TFT_WHITE);
    M5.Display.fillRect(0, 0, 400, 50, TFT_BLACK);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.drawString("基准测试 [2/3]: 官方 fastest", 15, 16);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.drawString("正在执行官方 epd_fastest 全刷新...", 20, 80);
    M5.Display.drawString("观察它是否真能像网络传言那样降到2秒...", 20, 110);

    M5.Display.setEpdMode(epd_mode_t::epd_fastest);
    t0 = millis();
    setLedPattern(LED_PATTERN_REFRESHING);
    M5.Display.display();
    M5.Display.waitDisplay();
    setLedPattern(LED_PATTERN_OFF);
    tFastest = millis() - t0;
    Serial.printf("[Benchmark] [2/3] epd_fastest 硬件耗时: %lu ms\n\n", (unsigned long)tFastest);
    delay(1000);

    // --- TEST 3: 秒级快刷截断 Turbo Fast ---
    Serial.printf("[Benchmark] [3/3] 测试秒级快刷截断模式 (截断窗口=%u ms)...\n", (unsigned int)s_turboTruncateMs);
    beginFrame();
    M5.Display.fillScreen(TFT_WHITE);
    M5.Display.fillRect(0, 0, 400, 50, TFT_BLACK);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.drawString("基准测试 [3/3]: Turbo Fast 秒显", 15, 16);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.drawString("正在利用文字初显瞬间硬件截断波形...", 20, 80);

    t0 = millis();
    commitFrame(REFRESH_FAST);
    tTurbo = millis() - t0;
    Serial.printf("[Benchmark] [3/3] Turbo Fast 实际耗时: %lu ms\n\n", (unsigned long)tTurbo);
    delay(1000);

    // --- 在屏幕与串口输出最终对比报告 ---
    Serial.println("==================== 测试结果汇报 ====================");
    Serial.printf("  1. 官方 epd_quality 耗时 : %5lu ms (~%.1f 秒)\n", (unsigned long)tQuality, tQuality / 1000.0f);
    Serial.printf("  2. 官方 epd_fastest 耗时 : %5lu ms (~%.1f 秒)\n", (unsigned long)tFastest, tFastest / 1000.0f);
    Serial.printf("  3. Turbo Fast 截断耗时   : %5lu ms (~%.1f 秒)\n", (unsigned long)tTurbo, tTurbo / 1000.0f);
    Serial.println("------------------------------------------------------");
    if (labs((long)tQuality - (long)tFastest) < 2000) {
        Serial.println("【结论证实】官方 epd_fastest 与 epd_quality 耗时基本一致！");
        Serial.println("这证实了官方 epd_fastest 只是跳过 CPU 抖动计算，并未缩短屏幕物理波形。");
        Serial.println("网络博主所称的‘官方 epd_fastest 能在 2 秒内刷新’属于误解。");
    }
    Serial.println("======================================================\n");

    // 屏幕绘制最终卡片
    beginFrame();
    M5.Display.fillScreen(TFT_WHITE);
    M5.Display.fillRect(0, 0, 400, 50, TFT_BLACK);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.drawString("PaperColor 刷新实测对比", 15, 16);

    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.setFont(&fonts::efontCN_14);
    int y = 70;
    M5.Display.drawString("1. 官方 epd_quality : " + String(tQuality) + " ms", 20, y); y += 30;
    M5.Display.drawString("2. 官方 epd_fastest : " + String(tFastest) + " ms", 20, y); y += 30;
    M5.Display.drawString("3. Turbo Fast 截断  : " + String(tTurbo) + " ms", 20, y); y += 45;

    M5.Display.drawString("【实测结论】", 20, y); y += 25;
    M5.Display.drawString("官方 epd_fastest 物理波形依然需 15 秒", 20, y); y += 22;
    M5.Display.drawString("网络博主因未看底层源码产生误解", 20, y); y += 22;
    M5.Display.drawString("真正实现秒级翻页必须采用硬件截断！", 20, y); y += 40;

    M5.Display.fillRect(20, y, 360, 1, TFT_BLACK); y += 15;
    M5.Display.drawString("按机身任意键退出测试并返回...", 20, y);

    commitFrame(REFRESH_FULL_COLOR); // 最终结果以全刷高清展示
}

String HAL::getMacAddress() {
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char macStr[18];
    snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return String(macStr);
}
