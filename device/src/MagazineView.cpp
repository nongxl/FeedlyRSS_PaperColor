#include "MagazineView.h"
#include "StorageManager.h"
#include "MiniZipReader.h"
#include "HAL.h"
#include "EpdFastRefreshTest.h"
#include <FS.h>
#include <SD.h>
#include <esp_heap_caps.h>

MagazineView& MagazineView::getInstance() {
    static MagazineView instance;
    return instance;
}

static String formatEnvHeaderText() {
    EnvSensorData env = HAL::getInstance().getEnvData();
    if (!env.valid) return "";
    return String(env.temperature, 1) + "℃ " + String((int)roundf(env.humidity)) + "%";
}

static String formatTimeHeaderText() {
    DateTimeInfo rtc = HAL::getInstance().getRTCDateTime();
    if (!rtc.valid) return "--:--";
    char buf[8];
    snprintf(buf, sizeof(buf), "%02d:%02d", rtc.hour, rtc.minute);
    return String(buf);
}

struct TrendPoint {
    uint32_t timestamp;
    float value;
    uint32_t color;
};

static void drawMiniTrendChart(
    int chartX, int chartTop, int chartW, int chartH,
    uint32_t windowSec, float minVal, float maxVal,
    const char* leftLabel, const char* midLabel, const char* rightLabel,
    int tickCount, const std::vector<TrendPoint>& points, uint32_t endDotColor
) {
    int axisY = chartTop + chartH;
    M5.Display.drawFastHLine(chartX, axisY, chartW, TFT_BLACK);
    for (int t = 0; t <= tickCount; t++) {
        int tx = chartX + (chartW - 1) * t / tickCount;
        M5.Display.drawFastVLine(tx, axisY, 3, TFT_BLACK);
    }

    M5.Display.setFont(&fonts::Font0);
    M5.Display.setTextSize(1);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    if (leftLabel) M5.Display.drawString(leftLabel, chartX, axisY + 3);
    if (midLabel) M5.Display.drawCenterString(midLabel, chartX + chartW / 2, axisY + 3);
    if (rightLabel) M5.Display.drawRightString(rightLabel, chartX + chartW, axisY + 3);

    if (points.empty()) return;

    float span = maxVal - minVal;
    if (span < 0.01f) span = 1.0f;

    time_t nowEpoch = time(nullptr);
    bool hasEpochWindow = (nowEpoch >= 1577836800L);

    std::vector<int> ptsX;
    std::vector<int> ptsY;
    std::vector<uint32_t> ptsCol;

    int n = (int)points.size();
    for (int i = 0; i < n; i++) {
        const auto& p = points[i];
        int px = chartX + chartW - 1;
        if (hasEpochWindow && p.timestamp >= 1577836800UL) {
            long ageSec = (long)nowEpoch - (long)p.timestamp;
            if (ageSec < 0) ageSec = 0;
            if (ageSec > (long)windowSec) continue;
            px = chartX + (int)(((long)(windowSec - (uint32_t)ageSec) * (long)(chartW - 1)) / (long)windowSec);
        } else if (n > 1) {
            px = chartX + (int)(((long)i * (long)(chartW - 1)) / (n - 1));
        }

        float norm = (p.value - minVal) / span;
        if (norm < 0.0f) norm = 0.0f;
        if (norm > 1.0f) norm = 1.0f;
        int py = axisY - (int)roundf(norm * (float)(chartH - 3)) - 2;
        ptsX.push_back(px);
        ptsY.push_back(py);
        ptsCol.push_back(p.color);
    }

    if (ptsX.size() == 1) {
        int px = ptsX[0];
        int py = ptsY[0];
        int segW = min(12, px - chartX + 1);
        M5.Display.drawFastHLine(max(chartX, px - segW + 1), py, segW, endDotColor);
        M5.Display.fillCircle(px, py, 2, endDotColor);
    } else if (ptsX.size() > 1) {
        for (size_t i = 1; i < ptsX.size(); i++) {
            M5.Display.drawLine(ptsX[i - 1], ptsY[i - 1], ptsX[i], ptsY[i], ptsCol[i]);
            M5.Display.drawLine(ptsX[i - 1], ptsY[i - 1] + 1, ptsX[i], ptsY[i] + 1, ptsCol[i]);
        }
        M5.Display.fillCircle(ptsX.back(), ptsY.back(), 2, endDotColor);
    }
}

void MagazineView::refreshScreen(bool full) {
    (void)full;
    HAL::getInstance().commitFrame();
}

void MagazineView::drawHeader(const String& leftText, const String& centerText, const String& rightText, bool inverted) {
    // Explicit 24-bit RGB888 colors: avoids M5GFX template converting 16-bit TFT_WHITE (0xFFFF) into Cyan (0x00FFFF)
    uint32_t bgCol = inverted ? 0xFFFFFF : 0x000000;
    uint32_t textCol = inverted ? 0x000000 : 0xFFFFFF;
    uint32_t accentCol = inverted ? 0x000000 : 0xFFFF00;

    M5.Display.fillRect(0, 0, 400, 36, bgCol);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextSize(1);

    // Left navigation hint / title
    int leftEdge = 12;
    if (leftText.length() > 0) {
        if (leftText.startsWith("[TOP]")) {
            M5.Display.setTextColor(accentCol, bgCol);
        } else {
            M5.Display.setTextColor(textCol, bgCol);
        }
        M5.Display.drawString(leftText, 12, 10);
        leftEdge = 12 + M5.Display.textWidth(leftText) + 8;
    }

    // Battery icon with percentage number rendered inside (unified with Cover banner design)
    auto bat = HAL::getInstance().getBatteryStatus();
    int rightEdge = 388;
    if (bat.percentage >= 0) {
        const int bW = 36;
        const int bH = 18;
        const int bX = 386 - bW; // 350..386
        const int bY = 9;        // Vertically centered in 36px header

        uint32_t borderCol = textCol;
        uint32_t fillCol   = inverted ? 0x000000 : 0xFFFFFF;
        uint32_t numCol    = inverted ? 0xFFFFFF : 0x000000;
        if (!inverted) {
            if (bat.is_charging) {
                fillCol = 0xFFFF00;
                numCol  = 0x000000;
            } else if (bat.percentage <= 20) {
                fillCol = 0xFF0000;
                numCol  = 0xFFFFFF;
            }
        }

        M5.Display.drawRect(bX, bY, bW, bH, borderCol);
        M5.Display.fillRect(bX + bW, bY + 5, 3, 8, borderCol); // Anode
        M5.Display.fillRect(bX + 2, bY + 2, bW - 4, bH - 4, fillCol);

        M5.Display.setFont(&fonts::efontCN_12);
        M5.Display.setTextSize(1);
        String pctStr = String(bat.percentage);
        if (bat.is_charging) pctStr = "+" + pctStr;
        M5.Display.setTextColor(numCol, fillCol);
        M5.Display.drawCenterString(pctStr, bX + bW / 2, bY + 3);

        // Restore header font for remaining elements
        M5.Display.setFont(&fonts::efontCN_14);
        rightEdge = bX - 8;
    }

    // Right text (e.g. Env "24.9℃ 45%")
    if (rightText.length() > 0) {
        M5.Display.setTextColor(accentCol, bgCol);
        M5.Display.drawRightString(rightText, rightEdge, 10);
        rightEdge -= (M5.Display.textWidth(rightText) + 8);
    }

    // Center text (e.g. Time "10:15"): prefer true screen center (x=200), clamp only if colliding
    if (centerText.length() > 0 && rightEdge > leftEdge + 24) {
        M5.Display.setTextColor(textCol, bgCol);
        int maxW = rightEdge - leftEdge;
        String c = centerText;
        while (c.length() > 0 && M5.Display.textWidth(c) > maxW) {
            // Trim UTF-8 safely by stepping back past continuation bytes
            int len = c.length() - 1;
            while (len > 0 && (c[len] & 0xC0) == 0x80) len--;
            c = c.substring(0, len);
        }
        if (c.length() < centerText.length() && c.length() > 2) {
            int len = c.length() - 1;
            while (len > 0 && (c[len] & 0xC0) == 0x80) len--;
            c = c.substring(0, len) + "..";
        }
        int halfW = M5.Display.textWidth(c) / 2;
        int centerX = 200;
        if (centerX - halfW < leftEdge || centerX + halfW > rightEdge) {
            centerX = (leftEdge + rightEdge) / 2;
        }
        M5.Display.drawCenterString(c, centerX, 10);
    }
}

void MagazineView::drawFooter(int current, int total, bool isSaved, bool inverted) {
    int y = 568;
    uint32_t bgCol = inverted ? 0x000000 : 0xFFFFFF;
    uint32_t lineCol = inverted ? 0xFFFFFF : 0x000000;
    uint32_t textCol = inverted ? 0xFFFFFF : 0x000000;
    uint32_t hintCol = inverted ? 0xFFFFFF : 0x000000;

    M5.Display.fillRect(0, y, 400, 32, bgCol);
    M5.Display.drawFastHLine(0, y, 400, lineCol);

    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextSize(1);

    // Compact reading progress bar on bottom-left
    int leftCursor = 12;
    if (total > 0) {
        int barW = 64;
        int filledW = (barW * (current + 1)) / total;
        M5.Display.drawRect(leftCursor, y + 11, barW, 10, lineCol);
        M5.Display.fillRect(leftCursor, y + 11, filledW, 10, lineCol);
        leftCursor += barW + 8;
    }

    // Compact SAVED badge next to progress bar
    if (isSaved) {
        uint32_t badgeBg = inverted ? 0xFFFFFF : 0xFFFF00;
        uint32_t badgeFg = 0x000000;
        M5.Display.fillRect(leftCursor, y + 7, 50, 18, badgeBg);
        M5.Display.drawRect(leftCursor, y + 7, 50, 18, lineCol);
        M5.Display.setTextColor(badgeFg, badgeBg);
        M5.Display.drawCenterString("SAVED", leftCursor + 25, y + 9);
        leftCursor += 56;
    }

    // Right side (from right to left): [TOP]目录 | page 1/5 | [UP/DOWN]翻页
    int rightCursor = 388;
    String tocHint = "[TOP]目录";
    M5.Display.setTextColor(hintCol, bgCol);
    M5.Display.drawRightString(tocHint, rightCursor, y + 9);
    rightCursor -= (M5.Display.textWidth(tocHint) + 10);

    if (total > 0) {
        String pageStr = String(current + 1) + "/" + String(total);
        M5.Display.setTextColor(textCol, bgCol);
        M5.Display.drawRightString(pageStr, rightCursor, y + 9);
        rightCursor -= (M5.Display.textWidth(pageStr) + 10);
    }

    M5.Display.setTextColor(hintCol, bgCol);
    M5.Display.drawRightString("[UP/DOWN]翻页", rightCursor, y + 9);
}

// ============================================================================
// On-device Spectra 6 Perceptual Floyd-Steinberg Dithering (PSRAM Offscreen)
// Gives Direct RSS / raw photos crisp magazine-grade color gradients while
// keeping text 100% pure black and maintaining ~8.3s PLL 100Hz refresh speed!
// Automatically skips already pre-dithered 6-color assets from Server Sync.
// ============================================================================
static inline bool isPureSpectra6Color(uint8_t r, uint8_t g, uint8_t b) {
    auto isExt = [](uint8_t v) { return v <= 16 || v >= 239; };
    if (!isExt(r) || !isExt(g) || !isExt(b)) return false;
    bool rb = (r >= 239), gb = (g >= 239), bb = (b >= 239);
    // Spectra 6 valid colors: Black(000), White(111), Red(100), Yellow(110), Blue(001), Green(010)
    // (Not Cyan 011, not Magenta 101)
    if (!rb && gb && bb) return false;
    if (rb && !gb && bb) return false;
    return true;
}

static void ditherSpriteToSpectra6(M5Canvas& sprite) {
    const int w = sprite.width();
    const int h = sprite.height();
    if (w <= 0 || h <= 0) return;

    // 1. Fast pre-dither detection: sample 64 grid points; if >= 95% are already pure Spectra 6, skip!
    int samples = 0, pureCount = 0;
    int stepX = std::max(1, w / 8);
    int stepY = std::max(1, h / 8);
    for (int sy = 0; sy < h; sy += stepY) {
        for (int sx = 0; sx < w; sx += stepX) {
            auto px = sprite.readPixelRGB(sx, sy);
            samples++;
            if (isPureSpectra6Color(px.r, px.g, px.b)) pureCount++;
        }
    }
    if (samples > 0 && (pureCount * 100 / samples) >= 95) {
        return; // Already pre-dithered by Server Sync
    }

    // Spectra 6 physical-response calibrated palette (matching) -> exact standard RGB888 (output for epd_fastest LUT)
    struct PalColor { int mr, mg, mb; uint8_t or_, og, ob; };
    static const PalColor PAL[6] = {
        {  20,  20,  22,   0,   0,   0 }, // Black
        { 246, 246, 242, 255, 255, 255 }, // White
        { 195,  42,  42, 255,   0,   0 }, // Red
        { 238, 215,  48, 255, 255,   0 }, // Yellow
        {  46,  86, 178,   0,   0, 255 }, // Blue
        {  54, 138,  72,   0, 255,   0 }  // Green
    };

    // Two rolling error rows in int16_t (3 channels per pixel), allocated in PSRAM/heap
    const size_t rowElems = (size_t)(w + 2) * 3;
    int16_t* errCur = (int16_t*)heap_caps_calloc(rowElems, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int16_t* errNxt = (int16_t*)heap_caps_calloc(rowElems, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!errCur || !errNxt) {
        if (errCur) free(errCur);
        if (errNxt) free(errNxt);
        return;
    }

    auto clamp255 = [](int v) -> int { return v < 0 ? 0 : (v > 255 ? 255 : v); };

    uint32_t t0 = millis();
    for (int y = 0; y < h; y++) {
        memset(errNxt, 0, rowElems * sizeof(int16_t));
        // Serpentine scanning eliminates directional striping artifacts
        bool leftToRight = ((y & 1) == 0);
        int xStart = leftToRight ? 0 : (w - 1);
        int xEnd   = leftToRight ? w : -1;
        int xStep  = leftToRight ? 1 : -1;

        for (int x = xStart; x != xEnd; x += xStep) {
            auto px = sprite.readPixelRGB(x, y);
            const size_t idx = (size_t)(x + 1) * 3;
            int r = clamp255((int)px.r + (errCur[idx + 0] >> 4));
            int g = clamp255((int)px.g + (errCur[idx + 1] >> 4));
            int b = clamp255((int)px.b + (errCur[idx + 2] >> 4));

            // Find closest Spectra 6 color using perceptual Redmean weighted RGB distance
            int bestIdx = 0;
            int32_t bestDist = 0x7FFFFFFF;
            for (int p = 0; p < 6; p++) {
                int dr = r - PAL[p].mr;
                int dg = g - PAL[p].mg;
                int db = b - PAL[p].mb;
                int rmean = (r + PAL[p].mr) >> 1;
                int32_t dist = (((512 + rmean) * dr * dr) >> 8) + 4 * dg * dg + (((767 - rmean) * db * db) >> 8);
                if (dist < bestDist) {
                    bestDist = dist;
                    bestIdx = p;
                }
            }

            const PalColor& chosen = PAL[bestIdx];
            sprite.drawPixel(x, y, M5.Display.color888(chosen.or_, chosen.og, chosen.ob));

            // Error diffusion with 85% damping (prevents speckle noise on flat light areas / skin tones)
            int er = ((r - chosen.mr) * 14) >> 4;
            int eg = ((g - chosen.mg) * 14) >> 4;
            int eb = ((b - chosen.mb) * 14) >> 4;

            const size_t idxFwd  = (size_t)(x + 1 + xStep) * 3;
            const size_t idxBack = (size_t)(x + 1 - xStep) * 3;

            errCur[idxFwd  + 0] += (int16_t)(er * 7);
            errCur[idxFwd  + 1] += (int16_t)(eg * 7);
            errCur[idxFwd  + 2] += (int16_t)(eb * 7);

            errNxt[idxBack + 0] += (int16_t)(er * 3);
            errNxt[idxBack + 1] += (int16_t)(eg * 3);
            errNxt[idxBack + 2] += (int16_t)(eb * 3);

            errNxt[idx     + 0] += (int16_t)(er * 5);
            errNxt[idx     + 1] += (int16_t)(eg * 5);
            errNxt[idx     + 2] += (int16_t)(eb * 5);

            errNxt[idxFwd  + 0] += (int16_t)(er * 1);
            errNxt[idxFwd  + 1] += (int16_t)(eg * 1);
            errNxt[idxFwd  + 2] += (int16_t)(eb * 1);
        }
        std::swap(errCur, errNxt);
    }

    free(errCur);
    free(errNxt);
    Serial.printf("[MagazineView] Spectra 6 Floyd-Steinberg dithered %dx%d in %lu ms.\n",
                  w, h, (unsigned long)(millis() - t0));
}

void MagazineView::drawAssetImage(uint32_t assetId, int x, int y, int w, int h, const String& caption) {
    StorageManager& storage = StorageManager::getInstance();
    String assetPath = storage.getAssetPath(assetId);

    bool rendered = false;
    int borderX = x, borderY = y, borderW = w, borderH = h;

    if (storage.fileExists(assetPath)) {
        File f = SD.open(assetPath.c_str(), FILE_READ);
        if (f) {
            size_t size = f.size();
            if (size > 0 && size <= 3 * 1024 * 1024) {
                uint8_t* buf = (uint8_t*)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (!buf) {
                    buf = (uint8_t*)malloc(size);
                }
                if (buf) {
                    size_t readBytes = f.read(buf, size);
                    if (readBytes == size && size > 8) {
                        uint32_t srcW = 0, srcH = 0;
                        enum ImgFmt { FMT_UNKNOWN = 0, FMT_PNG, FMT_JPG, FMT_BMP } fmt = FMT_UNKNOWN;

                        if (size >= 24 && buf[0] == 0x89 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G') {
                            fmt = FMT_PNG;
                            srcW = ((uint32_t)buf[16] << 24) | ((uint32_t)buf[17] << 16) | ((uint32_t)buf[18] << 8) | buf[19];
                            srcH = ((uint32_t)buf[20] << 24) | ((uint32_t)buf[21] << 16) | ((uint32_t)buf[22] << 8) | buf[23];
                        } else if (buf[0] == 0xFF && buf[1] == 0xD8) {
                            fmt = FMT_JPG;
                            size_t pos = 2;
                            while (pos + 9 < size && pos < 32768) {
                                if (buf[pos] != 0xFF) { pos++; continue; }
                                while (pos < size && buf[pos] == 0xFF) pos++;
                                if (pos >= size) break;
                                uint8_t marker = buf[pos++];
                                if (marker == 0xD9 || marker == 0xDA) break;
                                if (marker == 0xC0 || marker == 0xC1 || marker == 0xC2) {
                                    if (pos + 7 <= size) {
                                        srcH = ((uint32_t)buf[pos + 3] << 8) | buf[pos + 4];
                                        srcW = ((uint32_t)buf[pos + 5] << 8) | buf[pos + 6];
                                    }
                                    break;
                                } else {
                                    if (pos + 2 > size) break;
                                    uint16_t segLen = ((uint16_t)buf[pos] << 8) | buf[pos + 1];
                                    if (segLen < 2) break;
                                    pos += segLen;
                                }
                            }
                        } else if (buf[0] == 'B' && buf[1] == 'M' && size >= 26) {
                            fmt = FMT_BMP;
                            srcW = (uint32_t)buf[18] | ((uint32_t)buf[19] << 8) | ((uint32_t)buf[20] << 16) | ((uint32_t)buf[21] << 24);
                            int32_t rawH = (int32_t)((uint32_t)buf[22] | ((uint32_t)buf[23] << 8) | ((uint32_t)buf[24] << 16) | ((uint32_t)buf[25] << 24));
                            srcH = (uint32_t)(rawH < 0 ? -rawH : rawH);
                        }

                        float scale = 1.0f;
                        int drawW = w;
                        int drawH = h;
                        int drawX = x;
                        int drawY = y;
                        if (srcW > 0 && srcH > 0) {
                            scale = std::min(1.0f, std::min((float)w / (float)srcW, (float)h / (float)srcH));
                            drawW = std::max(1, (int)(srcW * scale));
                            drawH = std::max(1, (int)(srcH * scale));
                            drawX = x + (w - drawW) / 2;
                            drawY = y + (h - drawH) / 2;
                        }

                        // Decode into 24-bit PSRAM offscreen sprite, apply calibrated Spectra 6 Floyd-Steinberg dithering,
                        // then blit 1:1 into M5.Display framebuffer!
                        M5Canvas sprite(&M5.Display);
                        sprite.setPsram(true);
                        sprite.setColorDepth(24);
                        if (sprite.createSprite(drawW, drawH)) {
                            sprite.fillSprite(0xFFFFFF);
                            bool decOk = false;
                            if (fmt == FMT_PNG) {
                                decOk = (srcW > 0 && srcH > 0)
                                    ? sprite.drawPng(buf, size, 0, 0, 0, 0, 0, 0, scale, scale)
                                    : sprite.drawPng(buf, size, 0, 0, drawW, drawH);
                            } else if (fmt == FMT_JPG) {
                                decOk = (srcW > 0 && srcH > 0)
                                    ? sprite.drawJpg(buf, size, 0, 0, 0, 0, 0, 0, scale, scale)
                                    : sprite.drawJpg(buf, size, 0, 0, drawW, drawH);
                            } else if (fmt == FMT_BMP) {
                                decOk = (srcW > 0 && srcH > 0)
                                    ? sprite.drawBmp(buf, size, 0, 0, 0, 0, 0, 0, scale, scale)
                                    : sprite.drawBmp(buf, size, 0, 0, drawW, drawH);
                            } else {
                                decOk = sprite.drawPng(buf, size, 0, 0, drawW, drawH);
                                if (!decOk) decOk = sprite.drawJpg(buf, size, 0, 0, drawW, drawH);
                            }

                            if (decOk) {
                                ditherSpriteToSpectra6(sprite);
                                sprite.pushSprite(&M5.Display, drawX, drawY);
                                rendered = true;
                                borderX = drawX;
                                borderY = drawY;
                                borderW = drawW;
                                borderH = drawH;
                                Serial.printf("[MagazineView] Rendered dithered asset %u (%ux%u -> %dx%d, scale=%.2f)\n",
                                              assetId, srcW, srcH, drawW, drawH, scale);
                            }
                            sprite.deleteSprite();
                        } else {
                            // Fallback direct decode if PSRAM sprite allocation failed
                            if (fmt == FMT_PNG) {
                                rendered = (srcW > 0 && srcH > 0)
                                    ? M5.Display.drawPng(buf, size, drawX, drawY, 0, 0, 0, 0, scale, scale)
                                    : M5.Display.drawPng(buf, size, x, y, w, h);
                            } else if (fmt == FMT_JPG) {
                                rendered = (srcW > 0 && srcH > 0)
                                    ? M5.Display.drawJpg(buf, size, drawX, drawY, 0, 0, 0, 0, scale, scale)
                                    : M5.Display.drawJpg(buf, size, x, y, w, h);
                            } else if (fmt == FMT_BMP) {
                                rendered = M5.Display.drawBmp(buf, size, x, y, w, h);
                            }
                        }
                    }
                    free(buf);
                }
            }
            f.close();
        }
    }

    if (rendered) {
        M5.Display.drawRect(borderX, borderY, borderW, borderH, TFT_BLACK);
    } else {
        // Fallback: draw minimal frame only if file existed but was invalid
        if (storage.fileExists(assetPath)) {
            M5.Display.drawRect(x, y, w, h, TFT_BLACK);
            M5.Display.setFont(&fonts::efontCN_14);
            M5.Display.setTextColor(TFT_BLUE, TFT_WHITE);
            M5.Display.drawCenterString("[Media Asset #" + String(assetId) + "]", x + w / 2, y + h / 2 - 7);
        }
    }

    if (caption.length() > 0) {
        M5.Display.setFont(&fonts::efontCN_14);
        M5.Display.setTextColor(TFT_BLUE, TFT_WHITE);
        std::vector<String> capLines;
        ReaderLayout::measureTextLines(caption, 1, w - 8, capLines);
        if (!capLines.empty()) {
            M5.Display.drawCenterString(capLines[0], x + w / 2, y + h + 4);
        }
    }
}

void MagazineView::renderCover(const MagazineCatalog& catalog, int featuredIndex) {
    HAL& hal = HAL::getInstance();
    auto bat = hal.getBatteryStatus();
    auto rtc = hal.getRTCDateTime();
    auto env = hal.getEnvData();

    char timeBuf[16];
    char dateBuf[32];
    if (rtc.valid) {
        snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", rtc.hour, rtc.minute);
        snprintf(dateBuf, sizeof(dateBuf), "%04d年%02d月%02d日", rtc.year, rtc.month, rtc.day);
    } else {
        snprintf(timeBuf, sizeof(timeBuf), "--:--");
        snprintf(dateBuf, sizeof(dateBuf), "等待同步时间");
    }

    // Prepare entire 400x600 screen in PSRAM framebuffer offscreen (< 5ms)
    hal.beginFrame();
    M5.Display.fillScreen(TFT_WHITE);

    // 1. Top Brand Banner (PAPERFEED title matching banner height)
    const int bannerH = 48;
    M5.Display.fillRect(0, 0, 400, bannerH, TFT_BLACK);

    // PAPERFEED title enlarged both horizontally and vertically (harmonious proportions)
    // Shifted down by 1px (from -3 to -2) to break through and seamlessly merge with the white area below
    M5.Display.setFont(&fonts::efontCN_24_b);
    M5.Display.setTextSize(2.65f, 2.65f);
    M5.Display.setTextColor(TFT_WHITE); // Pure foreground white, transparent background
    M5.Display.drawString("PAPERFEED", 14, -2);
    M5.Display.setTextSize(1.0f); // Reset scale

    // Top-right battery icon with percentage number rendered inside the battery body
    if (bat.percentage >= 0) {
        const int bW = 36;
        const int bH = 18;
        const int bX = 386 - bW; // 350..386
        const int bY = 17;       // Vertically centered in 48px banner

        uint32_t fillCol = TFT_WHITE;
        uint32_t numCol  = TFT_BLACK;
        if (bat.is_charging) {
            fillCol = 0xFFFF00; // Yellow fill when charging
            numCol  = TFT_BLACK;
        } else if (bat.percentage <= 20) {
            fillCol = 0xFF0000; // Red fill on low battery
            numCol  = TFT_WHITE;
        }

        // Battery shell + anode nub
        M5.Display.drawRect(bX, bY, bW, bH, TFT_WHITE);
        M5.Display.fillRect(bX + bW, bY + 5, 3, 8, TFT_WHITE);
        M5.Display.fillRect(bX + 2, bY + 2, bW - 4, bH - 4, fillCol);

        // Percentage number centered inside battery icon
        M5.Display.setFont(&fonts::efontCN_12);
        M5.Display.setTextSize(1);
        String pctStr = String(bat.percentage);
        if (bat.is_charging) pctStr = "+" + pctStr;
        M5.Display.setTextColor(numCol, fillCol);
        M5.Display.drawCenterString(pctStr, bX + bW / 2, bY + 3);
    }

    // Ensure the margin between banner and env card (y: 48..56) is clean pure white
    M5.Display.fillRect(0, bannerH, 400, 8, TFT_WHITE);

    // 2. Expanded Environmental, Time & Battery Trend Card (y: 56..196, Height 140px)
    int envY = 56;
    int envH = 140;
    M5.Display.drawRect(14, envY, 372, envH, TFT_BLACK);
    M5.Display.drawRect(15, envY + 1, 370, envH - 2, TFT_BLACK); // 2px crisp border
    M5.Display.fillRect(16, envY + 2, 368, envH - 4, TFT_WHITE);  // Pure crisp white backdrop

    // Enlarged Date in top-left of Clock section
    M5.Display.setFont(&fonts::efontCN_16);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.drawString(String(dateBuf), 22, envY + 20);

    // Ultra-Large Clock (2x scaled 24pt bold -> 48px height)
    M5.Display.setFont(&fonts::efontCN_24_b);
    M5.Display.setTextSize(2);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.drawString(String(timeBuf), 22, envY + 56);
    M5.Display.setTextSize(1); // Reset size

    // Vertical Divider 1 (between Clock and Env/Battery, independent, does not cross H-line)
    M5.Display.drawFastVLine(162, envY + 10, envH - 20, TFT_BLACK);

    // Parallel Temperature & Humidity + 6h Trend Charts (y: envY+6 .. envY+86)
    std::vector<EnvSample> envHist;
    hal.getEnvHistory(envHist);

    if (env.valid) {
        char tBuf[24];
        snprintf(tBuf, sizeof(tBuf), "%.1f", env.temperature);
        M5.Display.setFont(&fonts::efontCN_12);
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        M5.Display.drawCenterString("温度", 216, envY + 6);

        M5.Display.setFont(&fonts::efontCN_24_b);
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        M5.Display.drawCenterString(String(tBuf) + "°", 216, envY + 20);

        // Temperature 6h Trend Chart (x: 172..262)
        float tMin = env.temperature, tMax = env.temperature;
        std::vector<TrendPoint> tPts;
        for (const auto& s : envHist) {
            if (s.temperature < tMin) tMin = s.temperature;
            if (s.temperature > tMax) tMax = s.temperature;
            tPts.push_back({s.timestamp, s.temperature, 0xFF0000});
        }
        float tMid = (tMin + tMax) * 0.5f;
        float tHalf = max(1.5f, (tMax - tMin) * 0.6f);
        drawMiniTrendChart(172, envY + 50, 90, 24, 21600UL, tMid - tHalf, tMid + tHalf,
                           "-6h", nullptr, "NOW", 2, tPts, 0xFF0000);

        // Vertical Divider 2 (between Temp and Humidity, height 76px, no intersection)
        M5.Display.drawFastVLine(270, envY + 8, 76, TFT_BLACK);

        // Hum Box: x=276..374
        char hBuf[24];
        snprintf(hBuf, sizeof(hBuf), "%.0f%%", env.humidity);
        M5.Display.setFont(&fonts::efontCN_12);
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        M5.Display.drawCenterString("湿度", 323, envY + 6);

        M5.Display.setFont(&fonts::efontCN_24_b);
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        M5.Display.drawCenterString(String(hBuf), 323, envY + 20);

        // Humidity 6h Trend Chart (x: 278..368)
        float hMin = env.humidity, hMax = env.humidity;
        std::vector<TrendPoint> hPts;
        for (const auto& s : envHist) {
            if (s.humidity < hMin) hMin = s.humidity;
            if (s.humidity > hMax) hMax = s.humidity;
            hPts.push_back({s.timestamp, s.humidity, 0x0000FF});
        }
        float hMid = (hMin + hMax) * 0.5f;
        float hHalf = max(5.0f, (hMax - hMin) * 0.6f);
        float hLo = max(0.0f, hMid - hHalf);
        float hHi = min(100.0f, hMid + hHalf);
        drawMiniTrendChart(278, envY + 50, 90, 24, 21600UL, hLo, hHi,
                           "-6h", nullptr, "NOW", 2, hPts, 0x0000FF);
    } else {
        M5.Display.setFont(&fonts::efontCN_14);
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        M5.Display.drawCenterString("SHT40 监测中", 268, envY + 34);
    }

    // Horizontal solid black separator above 24h battery trend chart (leaves gap with V-divider 162)
    M5.Display.drawFastHLine(170, envY + 90, 204, TFT_BLACK);

    // 24-Hour Battery Trend Line Chart (Y: 0..100% without Y-axis, X: 24h)
    std::vector<BatterySample> batHist;
    hal.getBatteryHistory(batHist);
    std::vector<TrendPoint> bPts;
    for (const auto& s : batHist) {
        bPts.push_back({s.timestamp, (float)s.percentage, s.is_charging ? 0x0000FFu : (uint32_t)TFT_BLACK});
    }
    uint32_t batDotCol = TFT_BLACK;
    if (!batHist.empty()) {
        batDotCol = batHist.back().is_charging ? 0x00AA00u : (batHist.back().percentage <= 20 ? 0xFF0000u : (uint32_t)TFT_BLACK);
    }
    drawMiniTrendChart(174, envY + 94, 198, 28, 86400UL, 0.0f, 100.0f,
                       "-24h", "-12h", "NOW", 4, bPts, batDotCol);

    // 3. Featured Lead Story / Continue Reading (Compact Height 130px, y: 206..336)
    int leadAreaY = 206;
    int leadAreaH = 130;
    M5.Display.drawRect(14, leadAreaY, 372, leadAreaH, TFT_BLACK);
    M5.Display.fillRect(14, leadAreaY, 372, 26, TFT_RED); // Red Background Header Banner
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_WHITE, TFT_RED);
    if (!catalog.articles.empty()) {
        if (featuredIndex < 0 || featuredIndex >= (int)catalog.articles.size()) {
            featuredIndex = 0;
        }
        const auto& lead = catalog.articles[featuredIndex];
        bool isResume = (lead.progress > 0.0f && lead.progress < 0.95f && lead.state != "READ");

        if (isResume) {
            M5.Display.drawString("CONTINUE · " + lead.feed_title, 22, leadAreaY + 5);
            char progBuf[32];
            snprintf(progBuf, sizeof(progBuf), "续读 (已阅 %d%%)", (int)(lead.progress * 100));
            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.drawRightString(progBuf, 376, leadAreaY + 6);
        } else {
            M5.Display.drawString("FEATURED STORY · " + lead.feed_title, 22, leadAreaY + 5);
            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.drawRightString(String(lead.estimated_reading_minutes) + " 分钟阅读", 376, leadAreaY + 6);
        }

        int contentY = leadAreaY + 34;
        int textX = 22;
        int textW = 356;

        // Check and render cover asset image if available
        if (lead.cover_asset_id > 0) {
            int imgW = 86;
            int imgH = 86;
            int imgX = 22;
            int imgY = contentY;
            drawAssetImage(lead.cover_asset_id, imgX, imgY, imgW, imgH, "");
            textX = imgX + imgW + 14; // 122
            textW = 376 - textX;      // ~254
        }

        // Article Title (2 to 3 lines, clean without redundant prompt pills)
        std::vector<String> lines;
        ReaderLayout::measureTextLines(lead.title, 2, textW, lines);
        M5.Display.setFont(&fonts::efontCN_16_b);
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        int curLineY = contentY + 2;
        for (size_t i = 0; i < lines.size() && i < 3; i++) {
            M5.Display.drawString(lines[i], textX, curLineY);
            curLineY += 26;
        }
    } else {
        M5.Display.drawString("WELCOME TO PAPERFEED", 22, leadAreaY + 5);
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        M5.Display.setFont(&fonts::efontCN_14);
        M5.Display.drawString("离线数字杂志已就绪，等待首次同步。", 24, leadAreaY + 40);
        M5.Display.drawString("按机身 [UP] 或 [TOP] 键连接 Wi-Fi 同步本期杂志", 24, leadAreaY + 70);
    }

    // 4. Feeds & Issue Statistics Dashboard (Detailed breakdown per subscription source)
    // Height 198px (y: 346..544)
    int dashY = 346;
    int dashH = 198;
    M5.Display.drawRect(14, dashY, 372, dashH, TFT_BLACK);
    M5.Display.fillRect(14, dashY, 372, 28, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawString("SUBSCRIPTION FEEDS  订阅源统计", 24, dashY + 6);

    String totalSummary = "共 " + String(catalog.total_articles) + " 篇 / " + String(catalog.total_reading_minutes) + " 分钟";
    M5.Display.drawRightString(totalSummary, 376, dashY + 6);

    // Group articles by feed_title and count
    struct FeedStat {
        String name;
        int count = 0;
    };
    std::vector<FeedStat> feedStats;
    for (const auto& art : catalog.articles) {
        String fname = art.feed_title.length() > 0 ? art.feed_title : "默认源";
        bool found = false;
        for (auto& fs : feedStats) {
            if (fs.name == fname) {
                fs.count++;
                found = true;
                break;
            }
        }
        if (!found) {
            FeedStat fs;
            fs.name = fname;
            fs.count = 1;
            feedStats.push_back(fs);
        }
    }

    int rowY = dashY + 35;
    M5.Display.setFont(&fonts::efontCN_14);
    if (feedStats.empty()) {
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        M5.Display.drawString("暂无订阅源数据，请先同步杂志。", 24, rowY);
    } else {
        size_t maxRows = std::min((size_t)5, feedStats.size());
        for (size_t i = 0; i < maxRows; i++) {
            const auto& fs = feedStats[i];
            M5.Display.fillRect(24, rowY + 5, 5, 5, TFT_BLUE); // Bullet point

            M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
            String nameStr = fs.name;
            if (M5.Display.textWidth(nameStr) > 230) {
                while (nameStr.length() > 3 && M5.Display.textWidth(nameStr + "...") > 230) {
                    nameStr.remove(nameStr.length() - 1);
                }
                nameStr += "...";
            }
            M5.Display.drawString(nameStr, 36, rowY);

            // Feed article count pill badge
            String countStr = String(fs.count) + " 篇";
            M5.Display.setTextColor(TFT_BLUE, TFT_WHITE);
            M5.Display.drawRightString(countStr, 372, rowY);

            rowY += 26;
            if (i + 1 < maxRows) {
                M5.Display.drawFastHLine(24, rowY - 5, 350, 0xDDDDDD);
            }
        }
    }

    // Footer inside Feeds Dashboard: Last Sync Time (left) + overflow feed count (right)
    int footerLineY = dashY + dashH - 25;
    M5.Display.drawFastHLine(24, footerLineY, 350, 0xCCCCCC);
    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextColor(0x555555, TFT_WHITE);

    String syncTimeLabel = "最近更新: 尚未同步";
    if (catalog.updated_at.length() >= 16) {
        // Format "YYYY-MM-DDTHH:MM:SS..." -> "MM-DD HH:MM"
        String mmdd = catalog.updated_at.substring(5, 10);
        String hhmm = catalog.updated_at.substring(11, 16);
        syncTimeLabel = "最近更新: " + mmdd + " " + hhmm;
    } else if (catalog.updated_at.length() > 0) {
        syncTimeLabel = "最近更新: " + catalog.updated_at;
    }
    M5.Display.drawString(syncTimeLabel, 24, footerLineY + 6);

    if (feedStats.size() > 5) {
        M5.Display.setTextColor(0x888888, TFT_WHITE);
        M5.Display.drawRightString("... 另有 " + String((int)feedStats.size() - 5) + " 个订阅源", 372, footerLineY + 6);
    }

    // 5. Bottom Navigation Guide
    M5.Display.fillRect(0, 552, 400, 48, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    if (catalog.articles.empty()) {
        M5.Display.drawCenterString("[TOP / UP] 连接 Wi-Fi 同步本期杂志", 200, 568);
    } else {
        M5.Display.drawCenterString("[UP] 同步  |  [DOWN] 目录  |  [TOP] 阅读 (长按设置)", 200, 568);
    }

    // Push complete frame in ONE single hardware refresh!
    hal.commitFrame();
}

void MagazineView::renderTOC(const MagazineCatalog& catalog, int selectedIndex, int pageOffset, int itemsPerPage) {
    if (itemsPerPage <= 0) itemsPerPage = 5;

    HAL& hal = HAL::getInstance();
    hal.beginFrame();
    M5.Display.fillScreen(TFT_WHITE);

    int totalArticles = catalog.articles.size();
    String envStr = formatEnvHeaderText();
    if (totalArticles <= 0) {
        drawHeader("导读目录", formatTimeHeaderText(), envStr);
        M5.Display.setFont(&fonts::efontCN_16_b);
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        M5.Display.drawCenterString("暂无离线文章，请先返回封面同步", 200, 280);
        hal.commitFrame(REFRESH_FAST);
        return;
    }

    if (selectedIndex < 0) selectedIndex = 0;
    if (selectedIndex >= totalArticles) selectedIndex = totalArticles - 1;

    // Calculate Page Offset (ensuring selectedIndex is always within [pageOffset, pageOffset + itemsPerPage - 1])
    if (pageOffset < 0 || pageOffset >= totalArticles) {
        pageOffset = selectedIndex;
    } else if (selectedIndex < pageOffset || selectedIndex >= pageOffset + itemsPerPage) {
        pageOffset = selectedIndex;
    }

    // Header: Left = 导读目录, Center = Time (HH:MM), Right = Env & Battery
    drawHeader("导读目录", formatTimeHeaderText(), envStr);

    StorageManager& storage = StorageManager::getInstance();

    // 1 Hero Card (Selected Article with Large Image) + Up to 4 Compact List Cards
    // Total Height: 194 + 4 * 72 + 4 * 6 = 506px (y = 42 .. 548, leaves comfortable breathing room above footer at 568)
    const int startY = 42;
    const int cardW = 376;
    const int cardX = 12;
    const int heroH = 194;
    const int compactH = 72;
    const int cardGap = 6;

    auto drawStatusBadge = [&](int px, int py, int pw, int ph, const ManifestItemBrief& a) {
        if (a.state == "READ") {
            M5.Display.fillRect(px, py, pw, ph, TFT_BLACK);
            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
            M5.Display.drawCenterString("已读", px + pw / 2, py + 2);
        } else if (a.is_saved) {
            M5.Display.fillRect(px, py, pw, ph, TFT_YELLOW);
            M5.Display.drawRect(px, py, pw, ph, TFT_BLACK);
            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(TFT_BLACK, TFT_YELLOW);
            M5.Display.drawCenterString("已收藏", px + pw / 2, py + 2);
        } else if (a.state == "DISMISSED") {
            M5.Display.fillRect(px, py, pw, ph, TFT_RED);
            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(TFT_WHITE, TFT_RED);
            M5.Display.drawCenterString("已跳过", px + pw / 2, py + 2);
        } else if (a.state == "IN_PROGRESS") {
            M5.Display.drawRect(px, py, pw, ph, TFT_BLUE);
            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(TFT_BLUE, TFT_WHITE);
            M5.Display.drawCenterString("在读", px + pw / 2, py + 2);
        } else {
            M5.Display.drawRect(px, py, pw, ph, TFT_BLACK);
            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
            M5.Display.drawCenterString(String(a.estimated_reading_minutes) + "分钟", px + pw / 2, py + 2);
        }
    };

    int curY = startY;

    for (int i = 0; i < itemsPerPage; i++) {
        int artIdx = pageOffset + i;
        if (artIdx >= totalArticles) break;

        const auto& art = catalog.articles[artIdx];
        bool isSelected = (artIdx == selectedIndex);
        bool isHero = isSelected;
        int cardH = isHero ? heroH : compactH;
        int cy = curY;
        curY += cardH + cardGap;

        if (isHero) {
            // =========================================================================
            // HERO CARD: Current Selected Article (Prominent Display & Large Photo)
            // =========================================================================
            M5.Display.drawRect(cardX, cy, cardW, cardH, TFT_BLACK);
            M5.Display.drawRect(cardX + 1, cy + 1, cardW - 2, cardH - 2, TFT_BLACK);
            M5.Display.fillRect(cardX + 2, cy + 2, 6, cardH - 4, TFT_BLUE);

            int contentX = cardX + 16;

            // 1. Line 1: Feed Title + Status Pill (y = cy + 8)
            M5.Display.setFont(&fonts::efontCN_14_b);
            M5.Display.setTextColor(TFT_BLUE, TFT_WHITE);
            String feedTag = "#" + String(artIdx + 1) + "  " + art.feed_title;
            M5.Display.drawString(feedTag, contentX, cy + 8);

            int pillW = 60;
            int pillH = 18;
            int pillX = cardX + cardW - pillW - 8;
            int pillY = cy + 7;
            drawStatusBadge(pillX, pillY, pillW, pillH, art);

            // 2. Main Content Area (Thumbnail & Title)
            bool hasThumb = (art.cover_asset_id > 0 && storage.fileExists(storage.getAssetPath(art.cover_asset_id)));
            if (hasThumb) {
                // Large Photo: 144x114
                int thumbW = 144;
                int thumbH = 114;
                int thumbX = cardX + cardW - thumbW - 10;
                int thumbY = cy + 32;
                drawAssetImage(art.cover_asset_id, thumbX, thumbY, thumbW, thumbH, "");
                M5.Display.drawRect(thumbX - 1, thumbY - 1, thumbW + 2, thumbH + 2, (uint32_t)0xD0D0D0);

                // Precise width limit with safety margin (fontSize=2 for 16px CJK metrics)
                int maxTitleW = thumbX - contentX - 12;
                std::vector<String> titleLines;
                ReaderLayout::measureTextLines(art.title, 2, maxTitleW, titleLines);

                M5.Display.setFont(&fonts::efontCN_16_b);
                M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
                int titleY = cy + 32;
                for (size_t l = 0; l < titleLines.size() && l < 4; l++) {
                    String lineStr = titleLines[l];
                    if (l == 3 && titleLines.size() > 4) {
                        if (lineStr.length() > 6) lineStr = lineStr.substring(0, lineStr.length() - 3) + "...";
                        else lineStr += "...";
                    }
                    M5.Display.drawString(lineStr, contentX, titleY + l * 26);
                }
            } else {
                int maxTitleW = cardW - 32;
                std::vector<String> titleLines;
                ReaderLayout::measureTextLines(art.title, 2, maxTitleW, titleLines);

                M5.Display.setFont(&fonts::efontCN_16_b);
                M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
                int titleY = cy + 34;
                for (size_t l = 0; l < titleLines.size() && l < 4; l++) {
                    String lineStr = titleLines[l];
                    if (l == 3 && titleLines.size() > 4) {
                        if (lineStr.length() > 6) lineStr = lineStr.substring(0, lineStr.length() - 3) + "...";
                        else lineStr += "...";
                    }
                    M5.Display.drawString(lineStr, contentX, titleY + l * 28);
                }
            }

            // 3. Line 4: Meta info (publish date & reading estimate, pure high-contrast black)
            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
            String dateStr = art.published_at.length() >= 10 ? art.published_at.substring(0, 10) : "";
            String metaText = dateStr.length() > 0 ? (dateStr + " · " + String(art.estimated_reading_minutes) + " 分钟阅读") : (String(art.estimated_reading_minutes) + " 分钟阅读");
            M5.Display.drawString(metaText, contentX, cy + 170);

        } else {
            // =========================================================================
            // COMPACT CARD: Subsequent Articles (Clean, Dense, Large Font, No Overflow)
            // =========================================================================
            M5.Display.drawRect(cardX, cy, cardW, cardH, (uint32_t)0xD0D0D0);

            int contentX = cardX + 10;

            // Line 1: Feed Title + Pill (y = cy + 5)
            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(TFT_BLUE, TFT_WHITE);
            String feedTag = "#" + String(artIdx + 1) + "  " + art.feed_title;
            M5.Display.drawString(feedTag, contentX, cy + 5);

            int pillW = 54;
            int pillH = 16;
            int pillX = cardX + cardW - pillW - 6;
            int pillY = cy + 5;
            drawStatusBadge(pillX, pillY, pillW, pillH, art);

            // Line 2 & 3: High-contrast 16px bold title, strictly bounded to prevent right overflow
            int maxTitleW = cardW - 28; // cardW=376, contentX=22 -> max right edge=370, well within border 388!
            std::vector<String> titleLines;
            ReaderLayout::measureTextLines(art.title, 2, maxTitleW, titleLines);

            if (!titleLines.empty()) {
                M5.Display.setFont(&fonts::efontCN_16_b);
                M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
                M5.Display.drawString(titleLines[0], contentX, cy + 24);

                if (titleLines.size() > 1) {
                    String line2 = titleLines[1];
                    if (titleLines.size() > 2) {
                        if (line2.length() > 6) line2 = line2.substring(0, line2.length() - 3) + "...";
                        else line2 += "...";
                    }
                    M5.Display.setFont(&fonts::efontCN_14_b);
                    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
                    M5.Display.drawString(line2, contentX, cy + 48);
                } else {
                    M5.Display.setFont(&fonts::efontCN_12);
                    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
                    String dateStr = art.published_at.length() >= 10 ? art.published_at.substring(0, 10) : "";
                    String metaText = dateStr.length() > 0 ? (dateStr + " · " + String(art.estimated_reading_minutes) + " 分钟阅读") : (String(art.estimated_reading_minutes) + " 分钟阅读");
                    M5.Display.drawString(metaText, contentX, cy + 48);
                }
            }
        }
    }

    // 3. Bottom Footer Bar
    int footerY = 568;
    M5.Display.fillRect(0, footerY, 400, 32, TFT_WHITE);
    M5.Display.drawFastHLine(0, footerY, 400, TFT_BLACK);

    String idxStr = "第" + String(selectedIndex + 1) + "/" + String(totalArticles) + "篇";
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextSize(1);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.drawRightString(idxStr, 388, footerY + 9);

    M5.Display.setTextColor(0x0000FF, TFT_WHITE);
    M5.Display.drawString("[UP/DOWN]切换 [长按]翻页 [TOP]阅读", 12, footerY + 9);

    hal.commitFrame(REFRESH_FAST);
}

void MagazineView::renderPage(const ArticleDetail& article, const RenderPage& page, int currentPage, int totalPages, bool isSaved, const String& nextArticleTitle) {
    HAL& hal = HAL::getInstance();

    bool hasImage = false;
    for (const auto& el : page.elements) {
        if (el.type == BLOCK_IMAGE || el.type == BLOCK_EXTERNAL_MEDIA) {
            hasImage = true;
            break;
        }
    }

    // 刷新模式策略：
    // - 默认 PLL 100Hz (0x07, ~8.3s)：完整正向直流平衡波形，文字与彩色插图均直接走 REFRESH_FAST，无需反白
    // - 实验性硬件截断 (TURBO_CUT)：仅文章后续纯文本页反白截断，首页与插图页回退原厂全刷
    bool isFirstPage = (currentPage == 0);
    DisplaySpeedProfile speedProf = hal.getDisplaySpeedProfile();
    bool useTurboCut = (!isFirstPage && !hasImage && speedProf == DISPLAY_SPEED_TURBO_CUT);
    bool useFastRefresh = (speedProf == DISPLAY_SPEED_PLL_100HZ) || useTurboCut;

    // 仅硬件截断模式需要反白预补偿；PLL 100Hz 走完整正向波形，不可反白！
    bool invertForTurbo = useTurboCut;

    // Explicit 24-bit RGB888 colors: use solid black for body/meta/footer text to avoid faint blue/gray on Spectra 6
    uint32_t cBg       = invertForTurbo ? 0x000000 : 0xFFFFFF;
    uint32_t cText     = invertForTurbo ? 0xFFFFFF : 0x000000;
    uint32_t cSubText  = invertForTurbo ? 0xFFFFFF : 0x000000;
    uint32_t cBar      = invertForTurbo ? 0xFFFFFF : 0x000000;

    // Prepare entire 400x600 reading page in PSRAM framebuffer offscreen
    hal.beginFrame();
    M5.Display.fillScreen(cBg);

    // 1. Top Header Bar: Left = Feed Title (e.g. 知乎日报), Center = Time (HH:MM), Right = Env & Battery
    String headerTitle = article.meta.feed_title.length() > 0 ? article.meta.feed_title : "PaperFeed";
    M5.Display.setFont(&fonts::efontCN_14);
    if (M5.Display.textWidth(headerTitle) > 130) {
        while (headerTitle.length() > 3 && M5.Display.textWidth(headerTitle + "..") > 130) {
            int len = headerTitle.length() - 1;
            while (len > 0 && (headerTitle[len] & 0xC0) == 0x80) len--;
            headerTitle = headerTitle.substring(0, len);
        }
        headerTitle += "..";
    }
    drawHeader(headerTitle, formatTimeHeaderText(), formatEnvHeaderText(), invertForTurbo);

    // 2. Render Page Content Elements
    for (const auto& el : page.elements) {
        switch (el.type) {
            case BLOCK_HEADING: {
                M5.Display.setFont(el.level <= 2 ? &fonts::efontCN_16_b : &fonts::efontCN_14_b);
                M5.Display.setTextSize(1);
                M5.Display.setTextColor(cText, cBg);
                M5.Display.drawString(el.text, el.x, el.y);
                break;
            }

            case BLOCK_PARAGRAPH: {
                M5.Display.setFont(el.level == 0 ? &fonts::efontCN_14 : &fonts::efontCN_16);
                M5.Display.setTextSize(1);
                M5.Display.setTextColor(el.level == 0 ? cSubText : cText, cBg);
                M5.Display.drawString(el.text, el.x, el.y);
                break;
            }

            case BLOCK_QUOTE: {
                M5.Display.fillRect(el.x - 10, el.y, 4, el.h, invertForTurbo ? 0xFFFFFF : 0xFF0000);
                M5.Display.setFont(&fonts::efontCN_16);
                M5.Display.setTextSize(1);
                M5.Display.setTextColor(cText, cBg);
                M5.Display.drawString(el.text, el.x, el.y);
                break;
            }

            case BLOCK_LIST: {
                M5.Display.setFont(&fonts::efontCN_16);
                M5.Display.setTextSize(1);
                M5.Display.setTextColor(cText, cBg);
                M5.Display.drawString(el.text, el.x, el.y);
                break;
            }

            case BLOCK_CODE: {
                M5.Display.drawRect(el.x - 4, el.y - 1, el.w + 8, el.h + 1, cBar);
                M5.Display.setFont(&fonts::efontCN_12);
                M5.Display.setTextSize(1);
                M5.Display.setTextColor(cText, cBg);
                M5.Display.drawString(el.text, el.x, el.y + 1);
                break;
            }

            case BLOCK_IMAGE: {
                drawAssetImage(el.asset_id, el.x, el.y, el.w, el.h, el.caption);
                break;
            }

            case BLOCK_EXTERNAL_MEDIA: {
                M5.Display.drawRect(el.x, el.y, el.w, el.h, 0x0000FF);
                M5.Display.fillRect(el.x, el.y, el.w, 24, 0x0000FF);
                M5.Display.setFont(&fonts::efontCN_14);
                M5.Display.setTextSize(1);
                M5.Display.setTextColor(0xFFFFFF, 0x0000FF);
                M5.Display.drawString("EXTERNAL MEDIA / 外部媒体", el.x + 8, el.y + 5);

                M5.Display.setTextColor(0x000000, 0xFFFFFF);
                M5.Display.drawString(el.text, el.x + 8, el.y + 32);
                M5.Display.setTextColor(0x0000FF, 0xFFFFFF);
                M5.Display.drawString(el.caption, el.x + 8, el.y + 54);

                if (el.extra.length() > 0) {
                    M5.Display.qrcode(el.extra.c_str(), el.x + el.w - 86, el.y + 68, 78, 2);
                    M5.Display.setTextColor(0x000000, 0xFFFFFF);
                    M5.Display.drawString("扫码查看原文媒体:", el.x + 8, el.y + 92);
                }
                break;
            }

            case BLOCK_HR: {
                M5.Display.drawFastHLine(el.x, el.y, el.w, cBar);
                break;
            }

            default:
                break;
        }
    }

    // 2.5 Next Article Preview on Final Page (if space permits)
    if (currentPage + 1 == totalPages && nextArticleTitle.length() > 0) {
        int maxY = 0;
        for (const auto& el : page.elements) {
            int bottom = el.y + el.h;
            if (bottom > maxY) maxY = bottom;
        }

        int previewY = maxY + 16;
        if (previewY < 515) { // Room available before footer
            M5.Display.drawFastHLine(14, previewY, 372, cBar);
            M5.Display.fillRect(14, previewY + 6, 4, 30, 0x0000FF);
            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(cText, cBg);
            M5.Display.drawString("下一篇预告 (按 DOWN 继续阅读):", 24, previewY + 6);

            M5.Display.setFont(&fonts::efontCN_14);
            M5.Display.setTextColor(cText, cBg);
            String titleText = nextArticleTitle;
            if (titleText.length() > 50) titleText = titleText.substring(0, 48) + "...";
            M5.Display.drawString(titleText, 24, previewY + 22);
        }
    }

    // 3. Bottom Footer Bar
    drawFooter(currentPage, totalPages, isSaved, invertForTurbo);

    // Smart Refresh:
    // - Page 0 (Entry from TOC) & Image pages: Full Quality 15s OTP Waveform (clears ghosting)
    // - Subsequent pure-text pages: Turbo Fast Refresh ~1.8s
    hal.commitFrame(useFastRefresh ? REFRESH_FAST : REFRESH_FULL_COLOR);
}

void MagazineView::renderSettings(int selectedIndex, const DeviceConfig& config) {
    HAL& hal = HAL::getInstance();
    hal.beginFrame();
    M5.Display.fillScreen(TFT_WHITE);

    // 1. Top Black Header Bar (48px)
    const int bannerH = 48;
    M5.Display.fillRect(0, 0, 400, bannerH, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_24_b);
    M5.Display.setTextSize(2.65f, 2.65f);
    M5.Display.setTextColor(TFT_WHITE);
    M5.Display.drawString("PAPERFEED", 14, -2);
    M5.Display.setTextSize(1.0f);

    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_WHITE);
    M5.Display.drawRightString("系统设置", 388, 17);

    // 2. Settings Items Definition
    struct SettingEntry {
        String title;
        String valText;
        String desc;
        uint32_t valColor;
    };

    std::vector<SettingEntry> items;

    // Item 0: Sync Mode
    bool isDirect = !config.sync_mode.equalsIgnoreCase("SERVER_SYNC");
    items.push_back({
        "1. 更新模式 (Sync Mode)",
        isDirect ? "● DIRECT_RSS (设备独立直连)" : "○ SERVER_SYNC (局域网服务器)",
        isDirect ? "脱离局域网 Python 服务端，设备直连 Wi-Fi 抓取资讯" : "通过局域网内运行的 PaperFeed 服务端增强同步",
        isDirect ? (uint32_t)TFT_BLUE : (uint32_t)0x008800
    });

    // Item 1: Scheduled Auto-Sync + Saved Wi-Fi count
    size_t wifiCount = config.getEffectiveWifiList().size();
    String autoVal;
    String autoDesc;
    uint32_t autoCol;
    if (config.auto_sync_enabled && config.auto_sync_per_day > 0) {
        char buf[64];
        snprintf(buf, sizeof(buf), "● 每天 %u 次 (%02u:00起 · 已记%u个Wi-Fi)",
                 config.auto_sync_per_day, config.auto_sync_start_hour, (unsigned)wifiCount);
        autoVal = String(buf);
        autoDesc = "休眠定时静默唤醒拉取新文章，自动保留未读内容";
        autoCol = (uint32_t)0x008800;
    } else {
        char buf[64];
        snprintf(buf, sizeof(buf), "○ 已关闭定时更新 (已记%u个Wi-Fi)", (unsigned)wifiCount);
        autoVal = String(buf);
        autoDesc = "按 [TOP] 键切换每天 1~4 次自动唤醒更新";
        autoCol = (uint32_t)TFT_BLACK;
    }
    items.push_back({
        "2. 每日自动更新 (Auto Sync)",
        autoVal,
        autoDesc,
        autoCol
    });

    // Item 2: Refresh Speed (3-stage cycle: PLL 100Hz -> Standard 50Hz -> Experimental Turbo Cut)
    DisplaySpeedProfile speedProf = hal.getDisplaySpeedProfile();
    String speedVal;
    String speedDesc;
    uint32_t speedCol;
    if (speedProf == DISPLAY_SPEED_PLL_100HZ) {
        speedVal  = "● PLL 100Hz 极速全彩 (~8.3s 推荐)";
        speedDesc = "日常阅读/目录/菜单提速 50% 无残影，回封面自动原厂深度保养";
        speedCol  = (uint32_t)0x008800;
    } else if (speedProf == DISPLAY_SPEED_STD_50HZ) {
        speedVal  = "○ 原厂 50Hz 标准基准 (~16s)";
        speedDesc = "全场景使用原厂默认 0x30=0x08 波形，极寒环境可选";
        speedCol  = (uint32_t)TFT_BLACK;
    } else {
        speedVal  = "▲ 硬件截断快刷实验 (~1.5s Turbo)";
        speedDesc = "纯文本极速截断，每 3 页自动执行一次清影全刷";
        speedCol  = (uint32_t)TFT_RED;
    }
    items.push_back({
        "3. 阅读翻页模式 (Display)",
        speedVal,
        speedDesc,
        speedCol
    });

    // Item 3: ED2208 SPI Register Fast-Refresh Lab
    items.push_back({
        "4. 波形提速实验 (ED2208 SPI)",
        "▶ 进入 0xE0/0xE5 高温 + 0x30 PLL 实测",
        "底层 SPI 注入寄存器并串口精确打印 0x12->BUSY 毫秒耗时",
        (uint32_t)0x9333ea
    });

    // 3. Render Items as Cards
    int cardY = 60;
    const int cardH = 88;
    const int cardGap = 12;

    for (size_t i = 0; i < items.size(); i++) {
        const auto& it = items[i];
        bool isSelected = ((int)i == selectedIndex);

        int cy = cardY + i * (cardH + cardGap);

        if (isSelected) {
            // Selected: 2px bold border + left accent bar
            M5.Display.drawRect(14, cy, 372, cardH, TFT_BLACK);
            M5.Display.drawRect(15, cy + 1, 370, cardH - 2, TFT_BLACK);
            M5.Display.fillRect(16, cy + 2, 8, cardH - 4, TFT_RED); // Left accent bar
        } else {
            M5.Display.drawRect(14, cy, 372, cardH, 0xAAAAAA);
        }

        // Title
        int textX = isSelected ? 32 : 24;
        M5.Display.setFont(&fonts::efontCN_16_b);
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        M5.Display.drawString(it.title, textX, cy + 9);

        // Value text (highlighted)
        M5.Display.setFont(&fonts::efontCN_14);
        M5.Display.setTextColor(it.valColor, TFT_WHITE);
        M5.Display.drawString(it.valText, textX, cy + 34);

        // Description
        M5.Display.setFont(&fonts::efontCN_12);
        M5.Display.setTextColor(0x555555, TFT_WHITE);
        M5.Display.drawString(it.desc, textX, cy + 60);
    }

    // 4. Bottom Footer Navigation Guide
    M5.Display.fillRect(0, 552, 400, 48, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawCenterString("[UP/DOWN] 盲选  |  [TOP] 切换/进入  |  [长按TOP] 返回", 200, 568);

    hal.commitFrame(REFRESH_FAST);
}

void MagazineView::renderEpdTestMenu(int selectedIndex) {
    HAL& hal = HAL::getInstance();
    hal.beginFrame();
    M5.Display.fillScreen(TFT_WHITE);

    // 1. Top Black Header Bar
    const int bannerH = 48;
    M5.Display.fillRect(0, 0, 400, bannerH, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_24_b);
    M5.Display.setTextSize(2.65f, 2.65f);
    M5.Display.setTextColor(TFT_WHITE);
    M5.Display.drawString("PAPERFEED", 14, -2);
    M5.Display.setTextSize(1.0f);

    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextColor(0xFFFF00, TFT_BLACK);
    M5.Display.drawRightString("ED2208", 388, 9);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawRightString("波形实验", 388, 26);

    EpdFastRefreshTest& tester = EpdFastRefreshTest::getInstance();

    // 2. Render 2 One-Click Auto Suites + 4 Quick Single-PLL Cards (6 * 72 + 5 * 8 = 472px, y: 56..528)
    const int cardY = 56;
    const int cardH = 72;
    const int cardGap = 8;

    for (int i = 0; i < 6; ++i) {
        bool isSelected = (i == selectedIndex);
        int cy = cardY + i * (cardH + cardGap);

        if (isSelected) {
            M5.Display.drawRect(14, cy, 372, cardH, TFT_BLACK);
            M5.Display.drawRect(15, cy + 1, 370, cardH - 2, TFT_BLACK);
            M5.Display.fillRect(16, cy + 2, 8, cardH - 4, TFT_RED);
        } else {
            M5.Display.drawRect(14, cy, 372, cardH, 0xAAAAAA);
        }

        int textX = isSelected ? 32 : 24;

        if (i == 0) {
            M5.Display.setFont(&fonts::efontCN_16_b);
            M5.Display.setTextColor(0x008800, TFT_WHITE);
            M5.Display.drawString("1. [阶段一] PLL 高位摸顶", textX, cy + 10);

            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(0x008800, TFT_WHITE);
            M5.Display.drawRightString("[AUTO x12]", 374, cy + 12);

            M5.Display.setTextColor(0x555555, TFT_WHITE);
            M5.Display.drawString("扫 0x07/0x09~0x0F/0x17/27/37/77 验证超频上限", textX, cy + 40);
        } else if (i == 1) {
            M5.Display.setFont(&fonts::efontCN_16_b);
            M5.Display.setTextColor(0x008800, TFT_WHITE);
            M5.Display.drawString("2. [阶段一] 温度深度探测", textX, cy + 10);

            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(0x008800, TFT_WHITE);
            M5.Display.drawRightString("[AUTO x5]", 374, cy + 12);

            M5.Display.setTextColor(0x555555, TFT_WHITE);
            M5.Display.drawString("测 5°C/0°C 低温 + 0xAA后提前注入 + 60°C叠加", textX, cy + 40);
        } else if (i == 2) {
            M5.Display.setFont(&fonts::efontCN_16_b);
            M5.Display.setTextColor(TFT_RED, TFT_WHITE);
            M5.Display.drawString("3. [阶段二] SPI读ID+PSR LUT", textX, cy + 10);

            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(TFT_RED, TFT_WHITE);
            M5.Display.drawRightString("[AUTO x7]", 374, cy + 12);

            M5.Display.setTextColor(0x555555, TFT_WHITE);
            M5.Display.drawString("读 0x70/71/40 + 测 PSR 切外部 1.2s 黑白 LUT", textX, cy + 40);
        } else if (i == 3) {
            M5.Display.setFont(&fonts::efontCN_16_b);
            M5.Display.setTextColor(TFT_BLUE, TFT_WHITE);
            M5.Display.drawString("4. [阶段二] 0x12+局部窗口", textX, cy + 10);

            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(TFT_BLUE, TFT_WHITE);
            M5.Display.drawRightString("[AUTO x6]", 374, cy + 12);

            M5.Display.setTextColor(0x555555, TFT_WHITE);
            M5.Display.drawString("探测 0x12 参数(00/01/02/04) + 0x83/0x90 局刷", textX, cy + 40);
        } else {
            int singleIdx = i - 4; // 0=原厂0x08, 1=PLL 0x07
            const auto& cfg = tester.getSinglePreset(singleIdx);
            const auto& res = tester.getSingleResult(singleIdx);

            M5.Display.setFont(&fonts::efontCN_16_b);
            M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
            M5.Display.drawString(String(i + 1) + ". " + cfg.shortLabel, textX, cy + 10);

            // Right-aligned measured 0x12 -> BUSY release ms badge
            M5.Display.setFont(&fonts::efontCN_14_b);
            if (res.executed && res.ok) {
                M5.Display.setTextColor(0x008800, TFT_WHITE);
                M5.Display.drawRightString(String(res.refreshBusyMs) + " ms", 374, cy + 12);
            } else if (res.executed && res.timedOut) {
                M5.Display.setTextColor(TFT_RED, TFT_WHITE);
                M5.Display.drawRightString("TIMEOUT", 374, cy + 12);
            } else {
                M5.Display.setTextColor(0x888888, TFT_WHITE);
                M5.Display.drawRightString("[待测]", 374, cy + 12);
            }

            char regDesc[64];
            snprintf(regDesc, sizeof(regDesc), "单测靶图画质: 0xE0=0x00, 0x30=0x%02X (%s)",
                     cfg.pllValue, cfg.overridePll ? "覆盖 PLL" : "原厂默认");
            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(0x555555, TFT_WHITE);
            M5.Display.drawString(regDesc, textX, cy + 40);
        }
    }

    // 3. Footer
    M5.Display.fillRect(0, 552, 400, 48, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawCenterString("[UP/DOWN] 盲选  |  [TOP] 执行  |  [长按TOP] 返回", 200, 568);

    hal.commitFrame(REFRESH_FAST);
}

void MagazineView::renderMainMenu(int selectedIndex) {
    HAL& hal = HAL::getInstance();
    hal.beginFrame();
    M5.Display.fillScreen(TFT_WHITE);

    // 1. Top Black Header Bar
    const int bannerH = 48;
    M5.Display.fillRect(0, 0, 400, bannerH, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_24_b);
    M5.Display.setTextSize(2.65f, 2.65f);
    M5.Display.setTextColor(TFT_WHITE);
    M5.Display.drawString("PAPERFEED", 14, -2);
    M5.Display.setTextSize(1.0f);

    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_WHITE);
    M5.Display.drawRightString("功能菜单", 388, 17);

    // 2. Menu Items
    struct MenuItem {
        String title;
        String badge;
        String desc;
        uint32_t badgeColor;
    };

    std::vector<MenuItem> items;
    items.push_back({
        "1. 电子书模式 (Bookshelf)",
        "EPUB / TXT",
        "阅读 SD 卡中的电子书，自动记忆断点与阅读进度",
        (uint32_t)TFT_BLUE
    });
    items.push_back({
        "2. 无线管理 (Web Portal)",
        "AP 热点",
        "开启手机 Wi-Fi 热点，管理 RSS 订阅、无线传书与配网",
        (uint32_t)0xd97706
    });
    items.push_back({
        "3. 立即同步 (Sync Now)",
        "Wi-Fi",
        "连接 Wi-Fi 同步最新 RSS 资讯与服务端推书",
        (uint32_t)0x008800
    });
    items.push_back({
        "4. 系统设置 (Settings)",
        "CONFIG",
        "配置更新模式、刷新速度与设备工作参数",
        (uint32_t)TFT_BLACK
    });
    items.push_back({
        "5. 电子相册 (Photo Frame)",
        "关机展示",
        "全屏展示自定义照片并彻底断电，作为永久桌面相框(0功耗)",
        (uint32_t)0x9333ea
    });
    items.push_back({
        "6. 快刷波形实验 (ED2208)",
        "SPI 实测",
        "注入 0xE0/0xE5 高温与 0x30 PLL 帧率并测 BUSY 耗时",
        (uint32_t)TFT_RED
    });

    // 3. Render Cards (6 * 72 + 5 * 8 = 472px, y: 56..528)
    int cardY = 56;
    const int cardH = 72;
    const int cardGap = 8;

    for (size_t i = 0; i < items.size(); i++) {
        const auto& it = items[i];
        bool isSelected = ((int)i == selectedIndex);
        int cy = cardY + i * (cardH + cardGap);

        if (isSelected) {
            M5.Display.drawRect(14, cy, 372, cardH, TFT_BLACK);
            M5.Display.drawRect(15, cy + 1, 370, cardH - 2, TFT_BLACK);
            M5.Display.fillRect(16, cy + 2, 8, cardH - 4, TFT_RED);
        } else {
            M5.Display.drawRect(14, cy, 372, cardH, 0xAAAAAA);
        }

        int textX = isSelected ? 32 : 24;
        M5.Display.setFont(&fonts::efontCN_16_b);
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        M5.Display.drawString(it.title, textX, cy + 10);

        // Badge pill
        M5.Display.setFont(&fonts::efontCN_12);
        M5.Display.setTextColor(it.badgeColor, TFT_WHITE);
        M5.Display.drawRightString("[" + it.badge + "]", 374, cy + 12);

        // Description
        M5.Display.setFont(&fonts::efontCN_12);
        M5.Display.setTextColor(0x555555, TFT_WHITE);
        M5.Display.drawString(it.desc, textX, cy + 38);
    }

    // 4. Footer
    M5.Display.fillRect(0, 552, 400, 48, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawCenterString("[UP/DOWN] 盲选  |  [TOP] 进入  |  [长按TOP] 返回", 200, 568);

    hal.commitFrame(REFRESH_FAST);
}

void MagazineView::renderPhotoFrame(const String& photoFilename) {
    HAL& hal = HAL::getInstance();

    if (photoFilename.length() == 0) {
        // Render friendly guide notice
        hal.beginFrame();
        M5.Display.fillScreen(TFT_WHITE);
        M5.Display.fillRect(0, 0, 400, 48, TFT_BLACK);
        M5.Display.setFont(&fonts::efontCN_24_b);
        M5.Display.setTextSize(2.65f, 2.65f);
        M5.Display.setTextColor(TFT_WHITE);
        M5.Display.drawString("PAPERFEED", 14, -2);
        M5.Display.setTextSize(1.0f);

        M5.Display.setFont(&fonts::efontCN_14);
        M5.Display.setTextColor(TFT_WHITE);
        M5.Display.drawRightString("电子相册", 388, 17);

        // Center Notice Box
        M5.Display.drawRect(24, 180, 352, 230, (uint32_t)0x9333ea);
        M5.Display.drawRect(25, 181, 350, 228, (uint32_t)0x9333ea);

        M5.Display.setFont(&fonts::efontCN_16_b);
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        M5.Display.drawCenterString("尚未上传相册照片", 200, 215);

        M5.Display.setFont(&fonts::efontCN_12);
        M5.Display.setTextColor(0x555555, TFT_WHITE);
        M5.Display.drawCenterString("请在首页长按 TOP 键进入【无线管理】", 200, 265);
        M5.Display.drawCenterString("手机连接热点后即可在网页端上传照片", 200, 295);
        M5.Display.drawCenterString("支持 PNG / JPG / BMP (推荐 400x600)", 200, 325);

        M5.Display.setFont(&fonts::efontCN_12);
        M5.Display.setTextColor(0x888888, TFT_WHITE);
        M5.Display.drawCenterString("3 秒后自动返回菜单...", 200, 375);

        hal.commitFrame(REFRESH_FULL_COLOR);
        delay(3000);
        return;
    }

    String fullPath = String(StorageManager::DIR_PHOTOS) + "/" + photoFilename;
    if (!SD.exists(fullPath.c_str())) {
        Serial.printf("[MagazineView] Photo file not found: %s\n", fullPath.c_str());
        return;
    }

    File f = SD.open(fullPath.c_str(), FILE_READ);
    if (!f) return;
    size_t size = f.size();
    if (size == 0) { f.close(); return; }

    uint8_t* buf = (uint8_t*)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) buf = (uint8_t*)malloc(size);
    if (!buf) {
        f.close();
        Serial.println("[MagazineView] Failed to allocate memory for photo");
        return;
    }

    size_t readBytes = f.read(buf, size);
    f.close();

    if (readBytes != size) {
        free(buf);
        return;
    }

    hal.beginFrame();
    M5.Display.fillScreen(TFT_WHITE);

    bool rendered = false;
    // Check PNG signature
    if (size >= 24 && buf[0] == 0x89 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G') {
        uint32_t pngW = ((uint32_t)buf[16] << 24) | ((uint32_t)buf[17] << 16) | ((uint32_t)buf[18] << 8) | buf[19];
        uint32_t pngH = ((uint32_t)buf[20] << 24) | ((uint32_t)buf[21] << 16) | ((uint32_t)buf[22] << 8) | buf[23];
        if (pngW > 0 && pngH > 0) {
            float scale = std::min(1.0f, std::min(400.0f / (float)pngW, 600.0f / (float)pngH));
            int drawW = std::max(1, (int)(pngW * scale));
            int drawH = std::max(1, (int)(pngH * scale));
            int drawX = (400 - drawW) / 2;
            int drawY = (600 - drawH) / 2;
            rendered = M5.Display.drawPng(buf, size, drawX, drawY, 0, 0, 0, 0, scale, scale);
        } else {
            rendered = M5.Display.drawPng(buf, size, 0, 0, 400, 600);
        }
    } else if (buf[0] == 0xFF && buf[1] == 0xD8) {
        rendered = M5.Display.drawJpg(buf, size, 0, 0, 400, 600);
    } else if (buf[0] == 'B' && buf[1] == 'M') {
        rendered = M5.Display.drawBmp(buf, size, 0, 0, 400, 600);
    } else {
        rendered = M5.Display.drawJpg(buf, size, 0, 0, 400, 600);
        if (!rendered) rendered = M5.Display.drawPng(buf, size, 0, 0, 400, 600);
        if (!rendered) rendered = M5.Display.drawBmp(buf, size, 0, 0, 400, 600);
    }

    free(buf);

    if (rendered) {
        Serial.printf("[MagazineView] Committing Photo Frame '%s' (REFRESH_FULL_COLOR)...\n", photoFilename.c_str());
        hal.setLedPattern(LED_PATTERN_SYNCING); // cyan breathing during full color waveform refresh
        hal.commitFrame(REFRESH_FULL_COLOR);
        hal.setLedPattern(LED_PATTERN_OFF);
    }
}

void MagazineView::renderUsbModal() {
    HAL& hal = HAL::getInstance();
    hal.beginFrame();
    M5.Display.fillScreen(TFT_WHITE);

    // Modal Card
    int mx = 20;
    int my = 120;
    int mw = 360;
    int mh = 340;

    M5.Display.drawRect(mx, my, mw, mh, TFT_BLACK);
    M5.Display.drawRect(mx + 1, my + 1, mw - 2, mh - 2, TFT_BLACK);
    M5.Display.fillRect(mx + 2, my + 2, mw - 4, 38, TFT_BLACK);

    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawString("文件传输 (USB 模式)", mx + 16, my + 10);

    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    int ty = my + 60;
    M5.Display.drawString("【功能预留说明】", mx + 16, ty); ty += 28;
    M5.Display.drawString("1. 原生 USB 读卡器模式正在底层适配中；", mx + 16, ty); ty += 26;
    M5.Display.drawString("2. 现阶段可通过局域网服务端上传推书；", mx + 16, ty); ty += 26;
    M5.Display.drawString("3. 或直接将 SD 卡插入电脑读卡器，", mx + 16, ty); ty += 26;
    M5.Display.drawString("   将 .epub / .txt 放入以下目录：", mx + 16, ty); ty += 26;

    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_BLUE, TFT_WHITE);
    M5.Display.drawString("/paperfeed/books/", mx + 30, ty); ty += 36;

    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextColor(0x666666, TFT_WHITE);
    M5.Display.drawString("格式要求: 免DRM的 .epub 或 UTF-8 编码 .txt", mx + 16, ty);

    // Bottom prompt
    M5.Display.fillRect(0, 552, 400, 48, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawCenterString("按任意键 [TOP/UP/DOWN] 返回菜单", 200, 568);

    hal.commitFrame(REFRESH_FAST);
}

void MagazineView::renderBookshelf(const std::vector<BookItem>& books, int selectedIndex, int pageOffset, int itemsPerPage) {
    HAL& hal = HAL::getInstance();
    hal.beginFrame();
    M5.Display.fillScreen(TFT_WHITE);

    // 1. Top Header Bar
    const int bannerH = 48;
    M5.Display.fillRect(0, 0, 400, bannerH, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_24_b);
    M5.Display.setTextSize(2.65f, 2.65f);
    M5.Display.setTextColor(TFT_WHITE);
    M5.Display.drawString("PAPERFEED", 14, -2);
    M5.Display.setTextSize(1.0f);

    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawRightString("电子书库", 388, 9);
    M5.Display.setTextColor(0xFFFF00, TFT_BLACK);
    M5.Display.drawRightString("共 " + String((int)books.size()) + " 本", 388, 26);

    // 2. Empty Shelf check
    if (books.empty()) {
        int emptyBoxY = 160;
        M5.Display.drawRect(20, emptyBoxY, 360, 220, 0xAAAAAA);
        M5.Display.setFont(&fonts::efontCN_16_b);
        M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
        M5.Display.drawCenterString("书库暂无书籍", 200, emptyBoxY + 30);

        M5.Display.setFont(&fonts::efontCN_14);
        M5.Display.setTextColor(0x555555, TFT_WHITE);
        M5.Display.drawCenterString("请使用局域网服务端推送书籍，", 200, emptyBoxY + 75);
        M5.Display.drawCenterString("或用电脑将 .epub / .txt 文件", 200, emptyBoxY + 105);
        M5.Display.drawCenterString("拷贝至 SD 卡 /paperfeed/books/ 目录", 200, emptyBoxY + 135);

        M5.Display.setFont(&fonts::efontCN_12);
        M5.Display.setTextColor(TFT_BLUE, TFT_WHITE);
        M5.Display.drawCenterString("支持格式: EPUB 与 TXT", 200, emptyBoxY + 175);
    } else {
        // Render up to itemsPerPage books
        int cardY = 60;
        const int cardH = 100;
        const int cardGap = 12;

        int total = (int)books.size();
        for (int i = 0; i < itemsPerPage; i++) {
            int bookIdx = pageOffset + i;
            if (bookIdx >= total) break;

            const auto& b = books[bookIdx];
            bool isSelected = (bookIdx == selectedIndex);
            int cy = cardY + i * (cardH + cardGap);

            if (isSelected) {
                M5.Display.drawRect(14, cy, 372, cardH, TFT_BLACK);
                M5.Display.drawRect(15, cy + 1, 370, cardH - 2, TFT_BLACK);
                M5.Display.fillRect(16, cy + 2, 8, cardH - 4, TFT_RED);
            } else {
                M5.Display.drawRect(14, cy, 372, cardH, 0xAAAAAA);
            }

            int textX = isSelected ? 32 : 24;

            // Format Badge
            M5.Display.setFont(&fonts::efontCN_12);
            if (b.format == BOOK_FORMAT_EPUB) {
                M5.Display.fillRect(textX, cy + 12, 42, 18, TFT_BLUE);
                M5.Display.setTextColor(TFT_WHITE, TFT_BLUE);
                M5.Display.drawString("EPUB", textX + 6, cy + 14);
            } else {
                M5.Display.fillRect(textX, cy + 12, 34, 18, 0x008800);
                M5.Display.setTextColor(TFT_WHITE, 0x008800);
                M5.Display.drawString("TXT", textX + 6, cy + 14);
            }

            // Title
            int titleX = textX + (b.format == BOOK_FORMAT_EPUB ? 50 : 42);
            M5.Display.setFont(&fonts::efontCN_16_b);
            M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
            String titleStr = b.title;
            if (M5.Display.textWidth(titleStr) > 280) {
                while (titleStr.length() > 3 && M5.Display.textWidth(titleStr + "...") > 280) {
                    titleStr.remove(titleStr.length() - 1);
                }
                titleStr += "...";
            }
            M5.Display.drawString(titleStr, titleX, cy + 12);

            // Progress Bar & Percentage
            int barY = cy + 44;
            int barW = 200;
            int barH = 6;
            M5.Display.drawRect(textX, barY, barW, barH, 0x888888);

            bool hasRead = (b.progress > 0.0001f || b.currentPage > 0 || b.currentChapter > 0 || b.fileOffset > 0);
            int fillW = 0;
            if (hasRead) {
                fillW = std::max(2, (int)(b.progress * (barW - 2)));
            }
            if (fillW > 0) {
                M5.Display.fillRect(textX + 1, barY + 1, fillW, barH - 2, TFT_BLUE);
            }

            // Progress Text Badge
            M5.Display.setFont(&fonts::efontCN_12);
            if (!hasRead) {
                M5.Display.setTextColor(0x777777, TFT_WHITE);
                M5.Display.drawString("未读 NEW", textX + barW + 10, barY - 4);
            } else if (b.progress >= 0.98f) {
                M5.Display.setTextColor(0x008800, TFT_WHITE);
                M5.Display.drawString("已读完 √", textX + barW + 10, barY - 4);
            } else {
                int pct = (int)round(b.progress * 100.0f);
                if (pct <= 0) pct = 1;
                M5.Display.setTextColor(TFT_BLUE, TFT_WHITE);
                M5.Display.drawString("已读 " + String(pct) + "%", textX + barW + 10, barY - 4);
            }

            // File Size / Info
            M5.Display.setFont(&fonts::efontCN_12);
            M5.Display.setTextColor(0x777777, TFT_WHITE);
            String sizeStr = "";
            if (b.fileSize >= 1048576) {
                sizeStr = String((float)b.fileSize / 1048576.0f, 1) + " MB";
            } else {
                sizeStr = String(b.fileSize / 1024) + " KB";
            }
            M5.Display.drawRightString(sizeStr, 372, cy + 72);

            // Bookmark hint
            if (hasRead) {
                String markHint = "读至 ";
                if (b.format == BOOK_FORMAT_EPUB) {
                    markHint += "第 " + String(b.currentChapter + 1) + " 章 第 " + String(b.currentPage + 1) + " 页";
                } else {
                    markHint += "第 " + String(b.currentPage + 1) + " 页";
                }
                M5.Display.drawString(markHint, textX, cy + 72);
            }
        }
    }

    // 4. Footer
    M5.Display.fillRect(0, 552, 400, 48, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawCenterString("[UP/DOWN] 选择  |  [TOP] 阅读  |  [长按TOP] 返回菜单", 200, 568);

    hal.commitFrame(REFRESH_FAST);
}

void MagazineView::renderBookPage(const BookItem& book, const RenderPage& page, float progress, int curPage, const String& chapterTitle) {
    HAL& hal = HAL::getInstance();
    hal.beginFrame();
    M5.Display.fillScreen(TFT_WHITE);

    // 1. Top Header (Slim border: Left = Book Title, Center = Time, Right = Chapter Title)
    M5.Display.drawFastHLine(14, 34, 372, 0x888888);
    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextColor(0x555555, TFT_WHITE);

    String topTitle = book.title;
    if (M5.Display.textWidth(topTitle) > 150) {
        while (topTitle.length() > 3 && M5.Display.textWidth(topTitle + "...") > 150) {
            int len = topTitle.length() - 1;
            while (len > 0 && (topTitle[len] & 0xC0) == 0x80) len--;
            topTitle = topTitle.substring(0, len);
        }
        topTitle += "...";
    }
    M5.Display.drawString(topTitle, 16, 14);

    // Center current time (HH:MM)
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.drawCenterString(formatTimeHeaderText(), 200, 14);

    M5.Display.setTextColor(0x555555, TFT_WHITE);
    if (chapterTitle.length() > 0) {
        String chapStr = chapterTitle;
        if (M5.Display.textWidth(chapStr) > 150) {
            while (chapStr.length() > 3 && M5.Display.textWidth(chapStr + "...") > 150) {
                int len = chapStr.length() - 1;
                while (len > 0 && (chapStr[len] & 0xC0) == 0x80) len--;
                chapStr = chapStr.substring(0, len);
            }
            chapStr += "...";
        }
        M5.Display.drawRightString(chapStr, 384, 14);
    }

    // 2. Page Elements (Body Text & Images)
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.setFont(&fonts::efontCN_14);

    bool hasImage = false;
    for (const auto& el : page.elements) {
        if (el.type == BLOCK_IMAGE) {
            hasImage = true;
            drawBookImage(book.filepath, el.extra, el.x, el.y, el.w, el.h);
        } else {
            M5.Display.drawString(el.text, el.x, el.y);
        }
    }

    // 3. Bottom Footer (Slim border)
    M5.Display.drawFastHLine(14, 566, 372, 0x888888);
    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextColor(0x555555, TFT_WHITE);
    M5.Display.drawString("[UP] 上页  [DOWN] 下页  [TOP] 退出", 16, 576);

    int pct = (int)round(progress * 100.0f);
    if (pct <= 0 && (curPage > 0 || progress > 0.0001f)) pct = 1;
    String rightInfo = String(pct) + "%  |  第 " + String(curPage + 1) + " 页";
    M5.Display.drawRightString(rightInfo, 384, 576);

    // PLL 100Hz (0x07) 为完整全彩直流平衡波形，文字与插图页均走 REFRESH_FAST (~8.3s)；
    // 仅实验性硬件截断模式遇插图时回退全刷
    DisplaySpeedProfile speedProf = hal.getDisplaySpeedProfile();
    bool useFastRefresh = (speedProf == DISPLAY_SPEED_PLL_100HZ) ||
                          (!hasImage && speedProf == DISPLAY_SPEED_TURBO_CUT);
    hal.commitFrame(useFastRefresh ? REFRESH_FAST : REFRESH_FULL_COLOR);
}

void MagazineView::drawBookImage(const String& epubPath, const String& imageZipPath, int x, int y, int w, int h) {
    if (epubPath.length() == 0 || imageZipPath.length() == 0) return;

    File file = StorageManager::getInstance().openFile(epubPath, FILE_READ);
    if (!file) return;

    std::vector<ZipEntry> entries;
    if (!MiniZipReader::listEntries(file, entries)) {
        file.close();
        return;
    }

    const ZipEntry* target = nullptr;
    for (const auto& e : entries) {
        if (e.filename.equalsIgnoreCase(imageZipPath)) {
            target = &e;
            break;
        }
    }

    if (!target) {
        // Fallback: check basename only
        String baseName = imageZipPath;
        int slash = baseName.lastIndexOf('/');
        if (slash >= 0) baseName = baseName.substring(slash + 1);

        for (const auto& e : entries) {
            if (e.filename.endsWith(baseName)) {
                target = &e;
                break;
            }
        }
    }

    if (!target) {
        file.close();
        Serial.printf("[MagazineView] Book image not found in epub: %s\n", imageZipPath.c_str());
        return;
    }

    std::vector<char> rawData;
    if (!MiniZipReader::extractFile(file, *target, rawData)) {
        file.close();
        Serial.printf("[MagazineView] Failed to extract book image: %s\n", imageZipPath.c_str());
        return;
    }
    file.close();

    const uint8_t* buf = (const uint8_t*)rawData.data();
    size_t size = rawData.size();
    if (size < 8) return;

    bool rendered = false;
    int borderX = x, borderY = y, borderW = w, borderH = h;

    // Detect PNG
    if (size >= 24 && buf[0] == 0x89 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G') {
        uint32_t pngW = ((uint32_t)buf[16] << 24) | ((uint32_t)buf[17] << 16) | ((uint32_t)buf[18] << 8) | buf[19];
        uint32_t pngH = ((uint32_t)buf[20] << 24) | ((uint32_t)buf[21] << 16) | ((uint32_t)buf[22] << 8) | buf[23];
        if (pngW > 0 && pngH > 0) {
            float scale = std::min(1.0f, std::min((float)w / (float)pngW, (float)h / (float)pngH));
            int drawW = std::max(1, (int)(pngW * scale));
            int drawH = std::max(1, (int)(pngH * scale));
            int drawX = x + (w - drawW) / 2;
            int drawY = y + (h - drawH) / 2;
            rendered = M5.Display.drawPng(buf, size, drawX, drawY, 0, 0, 0, 0, scale, scale);
            borderX = drawX; borderY = drawY; borderW = drawW; borderH = drawH;
        } else {
            rendered = M5.Display.drawPng(buf, size, x, y, w, h);
        }
    } else if (buf[0] == 0xFF && buf[1] == 0xD8) {
        rendered = M5.Display.drawJpg(buf, size, x, y, w, h);
    } else {
        rendered = M5.Display.drawPng(buf, size, x, y, w, h);
        if (!rendered) rendered = M5.Display.drawJpg(buf, size, x, y, w, h);
    }

    if (rendered) {
        M5.Display.drawRect(borderX, borderY, borderW, borderH, TFT_BLACK);
        Serial.printf("[MagazineView] Rendered book image: %s (%u bytes)\n", imageZipPath.c_str(), (unsigned)size);
    }
}

void MagazineView::renderWebPortal(const String& ssid, const String& ip) {
    HAL& hal = HAL::getInstance();
    hal.beginFrame();
    M5.Display.fillScreen(TFT_WHITE);

    // 1. Top Header Bar (48px)
    const int bannerH = 48;
    M5.Display.fillRect(0, 0, 400, bannerH, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_24_b);
    M5.Display.setTextSize(2.65f, 2.65f);
    M5.Display.setTextColor(TFT_WHITE);
    M5.Display.drawString("PAPERFEED", 14, -2);
    M5.Display.setTextSize(1.0f);

    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawRightString("无线管理", 388, 9);
    M5.Display.setTextColor(0xFFFF00, TFT_BLACK);
    M5.Display.drawRightString("Web Portal", 388, 26);

    // 2. Center QR Code (URL: http://192.168.4.1)
    String url = "http://" + ip;
    const int qrSize = 160;
    const int qrX = (400 - qrSize) / 2;
    const int qrY = 64;

    // Draw white background & black border for QR code
    M5.Display.drawRect(qrX - 4, qrY - 4, qrSize + 8, qrSize + 8, TFT_BLACK);
    M5.Display.qrcode(url.c_str(), qrX, qrY, qrSize, 3);

    // 3. Connection Info Card
    const int cardY = 240;
    M5.Display.drawRect(14, cardY, 372, 116, TFT_BLACK);
    M5.Display.fillRect(14, cardY, 8, 116, TFT_BLUE);

    M5.Display.setFont(&fonts::efontCN_14_b);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.drawString("热点名称 (SSID):", 32, cardY + 12);
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.setTextColor(TFT_BLUE, TFT_WHITE);
    M5.Display.drawString(ssid, 160, cardY + 10);

    M5.Display.setFont(&fonts::efontCN_14_b);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.drawString("访问网址 (URL):", 32, cardY + 44);
    M5.Display.setFont(&fonts::efontCN_16_b);
    M5.Display.setTextColor(0xd97706, TFT_WHITE); // Amber
    M5.Display.drawString(url, 160, cardY + 42);

    M5.Display.setFont(&fonts::efontCN_12);
    M5.Display.setTextColor(0x555555, TFT_WHITE);
    M5.Display.drawString("热点已启动且无需密码，连接后手机会自动弹出管理页", 32, cardY + 82);

    // 4. Feature Guide Cards
    const int guideY = 370;
    M5.Display.drawRect(14, guideY, 372, 166, 0xCCCCCC);

    M5.Display.setFont(&fonts::efontCN_14_b);
    M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
    M5.Display.drawString("手机连接后可支持的操作:", 26, guideY + 12);

    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.drawString("📰 统一管理 RSS 订阅源 (增/删/改/一键更新)", 26, guideY + 42);
    M5.Display.drawString("📚 手机本地无线传输电子书 (.epub / .txt)", 26, guideY + 74);
    M5.Display.drawString("⚙️ 扫描并配置墨水屏连接的家庭 Wi-Fi 网络", 26, guideY + 106);
    M5.Display.drawString("📊 查看设备 SD 空间、电池电量并清理文章", 26, guideY + 138);

    // 5. Bottom Navigation Footer
    M5.Display.fillRect(0, 552, 400, 48, TFT_BLACK);
    M5.Display.setFont(&fonts::efontCN_14);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawCenterString("点击 [TOP] 关闭热点并返回阅读", 200, 568);

    hal.commitFrame(REFRESH_FAST);
}

