#include "DirectRssEngine.h"
#include "StorageManager.h"
#include "PendingStateManager.h"
#include "ApiClient.h"
#include "HAL.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <esp_heap_caps.h>
#include <set>
#include <time.h>

DirectRssEngine& DirectRssEngine::getInstance() {
    static DirectRssEngine instance;
    return instance;
}

bool DirectRssEngine::init(const DeviceConfig& config) {
    _deviceConfig = config;
    if (!loadFeedsConfig()) {
        Serial.println("[DirectRSS] Feeds config not found or invalid, writing curated defaults as template...");
        resetToDefaultFeeds();
    }
    Serial.printf("[DirectRSS] Initialized with %d feeds (max %d articles/feed, unlimited imgs/article, total cap %d, images=%d)\n",
                  (int)_settings.feeds.size(), _settings.max_articles_per_feed,
                  _settings.max_total_cached_articles, _settings.download_images);
    Serial.flush();
    return true;
}

void DirectRssEngine::resetToDefaultFeeds() {
    // Curated default feeds: It, Forum, and Zhihu Daily (from OPML)
    _settings.max_articles_per_feed = 15;
    _settings.max_total_cached_articles = 100;
    _settings.download_images = true;
    _settings.http_timeout_ms = 15000;
    _settings.feeds.clear();

    _settings.feeds.push_back({1001, "知乎日报", "https://zhihurss.miantiao.me/daily"});
    _settings.feeds.push_back({1002, "少数派", "https://sspai.com/feed"});
    _settings.feeds.push_back({1003, "爱范儿", "https://www.ifanr.com/feed"});
    _settings.feeds.push_back({1004, "IT之家", "https://www.ithome.com/rss/"});
    _settings.feeds.push_back({1005, "极客公园", "http://feeds.geekpark.net/"});

    saveFeedsConfig();
}

bool DirectRssEngine::loadFeedsConfig() {
    StorageManager& storage = StorageManager::getInstance();
    if (!storage.fileExists(StorageManager::PATH_FEEDS_CONFIG)) {
        return false;
    }

    String content = storage.readString(StorageManager::PATH_FEEDS_CONFIG);
    if (content.length() == 0) return false;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, content);
    if (err) {
        Serial.printf("[DirectRSS] JSON deserialize error: %s\n", err.c_str());
        return false;
    }

    _settings.max_articles_per_feed = doc["max_articles_per_feed"] | 15;
    if (_settings.max_articles_per_feed < 1) _settings.max_articles_per_feed = 1;
    if (_settings.max_articles_per_feed > 50) _settings.max_articles_per_feed = 50;

    _settings.max_total_cached_articles = doc["max_total_cached_articles"] | 100;
    if (_settings.max_total_cached_articles < 20) _settings.max_total_cached_articles = 20;
    if (_settings.max_total_cached_articles > 300) _settings.max_total_cached_articles = 300;

    _settings.download_images = doc["download_images"] | true;
    _settings.http_timeout_ms = doc["http_timeout_ms"] | 15000;
    _settings.feeds.clear();

    JsonArray arr = doc["feeds"].as<JsonArray>();
    for (JsonObject obj : arr) {
        DirectFeedItem item;
        item.feed_id = obj["feed_id"] | 0;
        item.title = obj["title"] | "";
        item.url = obj["url"] | "";
        if (item.feed_id > 0 && item.url.length() > 0) {
            _settings.feeds.push_back(item);
        }
    }

    return (_settings.feeds.size() > 0);
}

bool DirectRssEngine::saveFeedsConfig() {
    StorageManager& storage = StorageManager::getInstance();
    JsonDocument doc;
    doc["max_articles_per_feed"] = _settings.max_articles_per_feed;
    doc["max_total_cached_articles"] = _settings.max_total_cached_articles;
    doc["download_images"] = _settings.download_images;
    doc["http_timeout_ms"] = _settings.http_timeout_ms;

    JsonArray arr = doc["feeds"].to<JsonArray>();
    for (const auto& f : _settings.feeds) {
        JsonObject obj = arr.add<JsonObject>();
        obj["feed_id"] = f.feed_id;
        obj["title"] = f.title;
        obj["url"] = f.url;
    }

    return storage.atomicWriteJson(StorageManager::PATH_FEEDS_CONFIG, doc, true);
}

bool DirectRssEngine::connectWiFi(SyncProgressCallback cb, bool silentMode) {
    auto networks = _deviceConfig.getEffectiveWifiList();
    if (networks.empty()) {
        _lastError = "未配置任何可用的 Wi-Fi 网络";
        return false;
    }

    if (cb) cb(SYNC_CONNECTING_WIFI, 0, 0, "正在搜索并连接已保存的 Wi-Fi...");
    String connectedSsid;
    bool ok = ApiClient::getInstance().connectBestWiFi(networks, _deviceConfig.wifi_timeout_ms, &connectedSsid, silentMode);
    if (!ok) {
        _lastError = "未能连接到任何已保存的 Wi-Fi";
        Serial.println("[DirectRSS] Multi-WiFi connection failed!");
        return false;
    }

    Serial.printf("[DirectRSS] Wi-Fi connected to '%s'! IP: %s, RSSI: %d dBm\n",
                  connectedSsid.c_str(), WiFi.localIP().toString().c_str(), WiFi.RSSI());

    // Promote connected Wi-Fi to primary slot so future reconnects are even faster
    if (connectedSsid.length() > 0 && _deviceConfig.promoteWifi(connectedSsid)) {
        StorageManager::getInstance().atomicWriteString(StorageManager::PATH_CONFIG, _deviceConfig.toJson());
    }

    // Start NTP time sync in background while fetching RSS feeds (UTC+8)
    configTime(8 * 3600, 0, "ntp.aliyun.com", "pool.ntp.org", "time.asia.apple.com");
    return true;
}

void DirectRssEngine::syncHardwareRtcFromNtp() {
    // Wait briefly if NTP hasn't settled yet (usually already done during RSS fetching)
    uint32_t waitStart = millis();
    time_t now = time(nullptr);
    while (now < 1700000000L && (millis() - waitStart) < 2500UL) {
        delay(100);
        now = time(nullptr);
    }

    if (now >= 1700000000L) {
        struct tm tmNow;
        localtime_r(&now, &tmNow);
        HAL::getInstance().setRTCDateTime(
            (uint16_t)(tmNow.tm_year + 1900),
            (uint8_t)(tmNow.tm_mon + 1),
            (uint8_t)tmNow.tm_mday,
            (uint8_t)tmNow.tm_hour,
            (uint8_t)tmNow.tm_min,
            (uint8_t)tmNow.tm_sec
        );
        Serial.printf("[DirectRSS] Hardware RTC synced from NTP: %04d-%02d-%02d %02d:%02d:%02d\n",
                      tmNow.tm_year + 1900, tmNow.tm_mon + 1, tmNow.tm_mday,
                      tmNow.tm_hour, tmNow.tm_min, tmNow.tm_sec);
    }
}

void DirectRssEngine::disconnectWiFi() {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    Serial.println("[DirectRSS] Wi-Fi disconnected.");
}

uint32_t DirectRssEngine::generateArticleId(uint32_t feedId, const String& linkOrTitle) {
    // 32-bit FNV-1a Hash for deterministic ID based on article URL / Title
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < linkOrTitle.length(); i++) {
        hash ^= (uint8_t)linkOrTitle[i];
        hash *= 16777619u;
    }
    // Keep it within a positive 31-bit integer
    uint32_t id = (feedId * 100000u) + (hash % 99999u);
    return id;
}

uint32_t DirectRssEngine::generateAssetId(uint32_t articleId, const String& imageUrl) {
    // Deterministic asset ID per (articleId, imageUrl) so multiple images per article
    // never collide and remain cache-reusable across syncs.
    String key = String(articleId) + "|" + imageUrl;
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < key.length(); i++) {
        hash ^= (uint8_t)key[i];
        hash *= 16777619u;
    }
    // Place in upper half of positive 31-bit space [0x40000001 .. 0x7FFFFFFF]
    uint32_t id = (hash & 0x3FFFFFFFu) | 0x40000000u;
    if (id == 0x40000000u) id = 0x40000001u;
    return id;
}

String DirectRssEngine::decodeHtmlEntities(const String& input) {
    String s = input;
    s.replace("&nbsp;", " ");
    s.replace("&amp;", "&");
    s.replace("&lt;", "<");
    s.replace("&gt;", ">");
    s.replace("&quot;", "\"");
    s.replace("&#39;", "'");
    s.replace("&apos;", "'");
    s.replace("&mdash;", "——");
    s.replace("&ndash;", "–");
    s.replace("&hellip;", "…");
    s.replace("&ldquo;", "“");
    s.replace("&rdquo;", "”");
    s.replace("&lsquo;", "‘");
    s.replace("&rsquo;", "’");
    return s;
}

String DirectRssEngine::normalizeImageUrl(const String& rawUrl) {
    String url = rawUrl;
    url.trim();
    url.replace("&amp;", "&");
    if (url.startsWith("//")) {
        url = "https:" + url;
    }
    // Rewrite CDN auto-WebP / WebP transform query params to JPEG so M5GFX can decode them reliably
    url.replace("/format,f_auto", "/format,f_jpg");
    url.replace("/format,webp", "/format,jpg");
    url.replace("/format/webp", "/format/jpg");
    url.replace("format=webp", "format=jpg");
    url.replace("wx_fmt=webp", "wx_fmt=jpeg");
    return url;
}

bool DirectRssEngine::isSupportedImageUrl(const String& url) {
    if (url.length() < 10) return false;
    if (!url.startsWith("http://") && !url.startsWith("https://")) return false;

    String lower = url;
    lower.toLowerCase();

    // Strip query string when checking extension
    int qPos = lower.indexOf('?');
    String pathOnly = (qPos >= 0) ? lower.substring(0, qPos) : lower;

    // Skip unsupported formats (M5GFX supports PNG/JPG/BMP, not GIF/WebP/SVG) and tracking pixels
    if (pathOnly.endsWith(".gif") || pathOnly.endsWith(".webp") || pathOnly.endsWith(".svg") ||
        pathOnly.endsWith(".ico") ||
        lower.indexOf("1x1") >= 0 || lower.indexOf("tracker") >= 0 ||
        lower.indexOf("pixel") >= 0 || lower.indexOf("emoji") >= 0 ||
        lower.indexOf("avatar") >= 0) {
        return false;
    }
    return true;
}

String DirectRssEngine::extractImageAttrFromTag(const String& imgTag) {
    // Prefer lazy-load real image URLs before fallback src=
    const char* attrs[] = {"data-original=", "data-actualsrc=", "data-src=", "src="};
    String lowerTag = imgTag;
    lowerTag.toLowerCase();

    for (const char* attr : attrs) {
        int pos = lowerTag.indexOf(attr);
        if (pos < 0) continue;
        // Ensure attribute boundary (preceded by whitespace)
        if (pos > 0) {
            char prev = lowerTag[pos - 1];
            if (prev != ' ' && prev != '\t' && prev != '\n' && prev != '\r') continue;
        }
        int valStart = pos + (int)strlen(attr);
        while (valStart < (int)imgTag.length() && imgTag[valStart] == ' ') valStart++;
        if (valStart >= (int)imgTag.length()) continue;

        char quoteChar = imgTag[valStart];
        int urlStart = valStart;
        if (quoteChar == '"' || quoteChar == '\'') {
            urlStart++;
        } else {
            quoteChar = ' ';
        }
        int urlEnd = imgTag.indexOf(quoteChar, urlStart);
        if (urlEnd < 0) urlEnd = imgTag.indexOf('>', urlStart);
        if (urlEnd < 0) urlEnd = imgTag.length();

        if (urlEnd > urlStart) {
            String url = normalizeImageUrl(imgTag.substring(urlStart, urlEnd));
            if (isSupportedImageUrl(url)) {
                return url;
            }
        }
    }
    return "";
}

String DirectRssEngine::extractEnclosureImageUrl(const String& itemXml) {
    // Check <enclosure ... url="..." type="image/..." /> or <media:content ... url="..." />
    const char* tags[] = {"<enclosure", "<media:content", "<media:thumbnail"};
    for (const char* tag : tags) {
        int pos = itemXml.indexOf(tag);
        while (pos >= 0) {
            int endPos = itemXml.indexOf('>', pos);
            if (endPos < 0) break;
            String tagStr = itemXml.substring(pos, endPos + 1);
            String lower = tagStr;
            lower.toLowerCase();

            bool looksLikeImage = (strcmp(tag, "<media:thumbnail") == 0) ||
                                  (lower.indexOf("image/") >= 0) ||
                                  (lower.indexOf("medium=\"image\"") >= 0) ||
                                  (lower.indexOf(".jpg") >= 0) ||
                                  (lower.indexOf(".jpeg") >= 0) ||
                                  (lower.indexOf(".png") >= 0);
            if (looksLikeImage) {
                int urlAttr = lower.indexOf("url=");
                if (urlAttr >= 0) {
                    int valStart = urlAttr + 4;
                    char q = tagStr[valStart];
                    int uStart = (q == '"' || q == '\'') ? (valStart + 1) : valStart;
                    int uEnd = (q == '"' || q == '\'') ? tagStr.indexOf(q, uStart) : tagStr.indexOf(' ', uStart);
                    if (uEnd > uStart) {
                        String u = normalizeImageUrl(tagStr.substring(uStart, uEnd));
                        if (isSupportedImageUrl(u)) return u;
                    }
                }
            }
            pos = itemXml.indexOf(tag, endPos + 1);
        }
    }
    return "";
}

void DirectRssEngine::parseHtmlBlocks(const String& rawHtml, std::vector<DirectParsedBlock>& outBlocks) {
    outBlocks.clear();
    if (rawHtml.length() == 0) return;

    // Many RSS/Atom feeds (e.g. ITHome, sspai) XML-escape HTML inside <description>/<content>
    // as &lt;p&gt;...&lt;img src=&quot;...&quot;&gt; instead of wrapping in CDATA.
    // Unescape tag entities BEFORE running the HTML tag parser!
    String html = rawHtml;
    for (int pass = 0; pass < 2; pass++) {
        if (html.indexOf("&lt;") >= 0 || html.indexOf("&#60;") >= 0) {
            html.replace("&amp;", "&");
            html.replace("&lt;", "<");
            html.replace("&#60;", "<");
            html.replace("&gt;", ">");
            html.replace("&#62;", ">");
            html.replace("&quot;", "\"");
            html.replace("&#34;", "\"");
            html.replace("&#39;", "'");
            html.replace("&apos;", "'");
        } else {
            break;
        }
    }

    String currentText;
    currentText.reserve(512);

    auto flushText = [&]() {
        if (currentText.length() == 0) return;
        String decoded = decodeHtmlEntities(currentText);
        currentText = "";

        int start = 0;
        while (start < (int)decoded.length()) {
            int end = decoded.indexOf("\n\n", start);
            if (end < 0) end = decoded.length();

            String para = decoded.substring(start, end);
            para.trim();
            para.replace('\r', ' ');
            para.replace('\n', ' ');
            while (para.indexOf("  ") >= 0) {
                para.replace("  ", " ");
            }

            if (para.length() >= 2) {
                DirectParsedBlock blk;
                blk.is_image = false;
                blk.content = para;
                outBlocks.push_back(blk);
            }
            start = end + 2;
        }
    };

    bool inTag = false;
    bool inScriptOrStyle = false;
    String rawTag;
    rawTag.reserve(256);

    for (size_t i = 0; i < html.length(); i++) {
        char c = html[i];

        if (c == '<') {
            inTag = true;
            rawTag = "<";
            continue;
        }

        if (inTag) {
            if (rawTag.length() < 2048) {
                rawTag += c;
            }
            if (c == '>') {
                inTag = false;
                // Extract tag name
                String tagName;
                for (size_t k = 1; k < rawTag.length(); k++) {
                    char tc = rawTag[k];
                    if (tc == ' ' || tc == '\t' || tc == '\n' || tc == '\r' || tc == '>' || (tc == '/' && k > 1)) {
                        break;
                    }
                    tagName += tc;
                }
                tagName.toLowerCase();

                if (tagName == "img" && !inScriptOrStyle) {
                    String imgUrl = extractImageAttrFromTag(rawTag);
                    if (imgUrl.length() > 0) {
                        flushText();
                        // Deduplicate consecutive identical image URLs
                        bool dup = false;
                        for (const auto& existing : outBlocks) {
                            if (existing.is_image && existing.content == imgUrl) {
                                dup = true;
                                break;
                            }
                        }
                        if (!dup) {
                            DirectParsedBlock imgBlk;
                            imgBlk.is_image = true;
                            imgBlk.content = imgUrl;
                            outBlocks.push_back(imgBlk);
                        }
                    }
                } else if (tagName == "p" || tagName == "/p" ||
                           tagName == "br" || tagName == "div" || tagName == "/div" ||
                           tagName == "h1" || tagName == "h2" || tagName == "h3" ||
                           tagName == "h4" || tagName == "h5" || tagName == "h6" ||
                           tagName == "/h1" || tagName == "/h2" || tagName == "/h3" ||
                           tagName == "blockquote" || tagName == "/blockquote" ||
                           tagName == "li" || tagName == "/li" || tagName == "figure" || tagName == "/figure") {
                    currentText += "\n\n";
                } else if (tagName == "script" || tagName == "style") {
                    inScriptOrStyle = true;
                } else if (tagName == "/script" || tagName == "/style") {
                    inScriptOrStyle = false;
                }
                rawTag = "";
            }
            continue;
        }

        if (!inScriptOrStyle) {
            currentText += c;
        }
    }

    flushText();
}

String DirectRssEngine::extractTagValue(const char* xml, const char* startTag, const char* endTag, size_t maxLen) {
    if (!xml) return "";
    const char* pStart = strstr(xml, startTag);
    if (!pStart) return "";
    pStart += strlen(startTag);

    const char* pEnd = strstr(pStart, endTag);
    if (!pEnd) return "";

    size_t len = pEnd - pStart;
    if (maxLen > 0 && len > maxLen) len = maxLen;

    String val;
    val.concat(pStart, len);
    val.trim();

    // Strip <![CDATA[ ... ]]>
    if (val.startsWith("<![CDATA[") && val.endsWith("]]>")) {
        val = val.substring(9, val.length() - 3);
        val.trim();
    }
    return val;
}

bool DirectRssEngine::fetchFeedContent(const String& url, char*& outBuf, size_t& outLen) {
    outBuf = nullptr;
    outLen = 0;

    Serial.printf("[DirectRSS] -> 正在发起 HTTPS 请求: %s ...\n", url.c_str());
    Serial.flush();

    WiFiClientSecure client;
    client.setInsecure(); // Standard IoT practice for reading public RSS feeds without CA bundle overhead
    client.setTimeout(15000);

    HTTPClient http;
    http.setUserAgent("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 PaperFeed/1.0");
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setTimeout(_settings.http_timeout_ms);

    if (!http.begin(client, url)) {
        Serial.printf("[DirectRSS] HTTPClient.begin failed for: %s\n", url.c_str());
        Serial.flush();
        return false;
    }

    uint32_t reqStartMs = millis();
    int httpCode = http.GET();
    uint32_t reqElapsedMs = millis() - reqStartMs;

    if (httpCode != HTTP_CODE_OK && httpCode != HTTP_CODE_MOVED_PERMANENTLY) {
        Serial.printf("[DirectRSS] HTTP GET 失败 (状态码: %d, 耗时 %u ms): %s\n", httpCode, reqElapsedMs, url.c_str());
        Serial.flush();
        http.end();
        return false;
    }

    // Use up to 1MB PSRAM buffer so large full-text RSS feeds with 20+ items are never truncated
    int len = http.getSize();
    size_t allocSize = (len > 0) ? (size_t)len + 1 : 768 * 1024;
    if (allocSize > 1024 * 1024) allocSize = 1024 * 1024;

    outBuf = (char*)heap_caps_malloc(allocSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!outBuf) {
        Serial.println("[DirectRSS] Failed to allocate PSRAM for feed download!");
        Serial.flush();
        http.end();
        return false;
    }

    WiFiClient* stream = http.getStreamPtr();
    size_t totalRead = 0;
    uint32_t startMs = millis();

    while (http.connected() && (len < 0 || totalRead < (size_t)len)) {
        size_t avail = stream->available();
        if (avail) {
            size_t toRead = avail;
            if (totalRead + toRead >= allocSize - 1) {
                toRead = allocSize - 1 - totalRead;
            }
            if (toRead == 0) break;

            int bytesRead = stream->readBytes((uint8_t*)outBuf + totalRead, toRead);
            if (bytesRead > 0) {
                totalRead += bytesRead;
            }
        } else {
            delay(10);
        }
        if (millis() - startMs > _settings.http_timeout_ms) {
            Serial.println("[DirectRSS] Feed download timeout reached!");
            Serial.flush();
            break;
        }
    }

    outBuf[totalRead] = '\0';
    outLen = totalRead;
    http.end();

    Serial.printf("[DirectRSS] <- 成功获取 XML 数据: %u 字节 (HTTP %d, 耗时 %u ms)\n",
                  (unsigned)outLen, httpCode, reqElapsedMs);
    Serial.flush();
    return (outLen > 100);
}

AssetDownloadStatus DirectRssEngine::downloadAsset(uint32_t assetId, const String& imageUrl, size_t* outDetectedBytes) {
    if (outDetectedBytes) *outDetectedBytes = 0;
    if (!isSupportedImageUrl(imageUrl)) return ASSET_DOWNLOAD_FAILED;

    StorageManager& storage = StorageManager::getInstance();
    String assetPath = storage.getAssetPath(assetId);

    // If file already exists and has reasonable size, skip download
    if (storage.fileExists(assetPath) && storage.getFileSize(assetPath) > 512) {
        return ASSET_DOWNLOAD_OK;
    }

    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(15000);

    HTTPClient http;
    http.setUserAgent("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 PaperFeed/1.0");
    http.addHeader("Accept", "image/jpeg,image/png,image/bmp,*/*;q=0.5");
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setTimeout(15000);

    if (!http.begin(client, imageUrl)) {
        return ASSET_DOWNLOAD_FAILED;
    }

    int httpCode = http.GET();
    if (httpCode != HTTP_CODE_OK) {
        Serial.printf("[DirectRSS] Image GET failed: %d (%s)\n", httpCode, imageUrl.c_str());
        http.end();
        return ASSET_DOWNLOAD_FAILED;
    }

    int len = http.getSize();
    if (len > (int)MAX_SINGLE_IMAGE_BYTES) {
        if (outDetectedBytes) *outDetectedBytes = (size_t)len;
        Serial.printf("[DirectRSS] Image too large (%d bytes > %u bytes limit), skipped with note\n",
                      len, (unsigned)MAX_SINGLE_IMAGE_BYTES);
        http.end();
        return ASSET_DOWNLOAD_TOO_LARGE;
    }

    String tempPath = storage.getAssetTempPath(assetId);
    File f = storage.openFile(tempPath, FILE_WRITE);
    if (!f) {
        http.end();
        return ASSET_DOWNLOAD_FAILED;
    }

    WiFiClient* stream = http.getStreamPtr();
    uint8_t chunk[2048];
    uint8_t headerMagic[4] = {0};
    size_t totalWritten = 0;
    bool exceededLimit = false;
    uint32_t startMs = millis();

    while (http.connected() && (len < 0 || totalWritten < (size_t)len)) {
        size_t avail = stream->available();
        if (avail) {
            size_t toRead = (avail > sizeof(chunk)) ? sizeof(chunk) : avail;
            if (totalWritten + toRead > MAX_SINGLE_IMAGE_BYTES) {
                exceededLimit = true;
                if (outDetectedBytes) *outDetectedBytes = (len > 0) ? (size_t)len : (totalWritten + toRead);
                break;
            }
            int r = stream->readBytes(chunk, toRead);
            if (r > 0) {
                if (totalWritten < 4) {
                    for (int k = 0; k < r && (totalWritten + k) < 4; k++) {
                        headerMagic[totalWritten + k] = chunk[k];
                    }
                }
                f.write(chunk, r);
                totalWritten += r;
            }
        } else {
            delay(5);
        }
        if (millis() - startMs > 18000) break;
    }

    f.flush();
    f.close();
    http.end();

    if (exceededLimit) {
        storage.deleteFile(tempPath);
        Serial.printf("[DirectRSS] Streamed image exceeded %u bytes limit, skipped with note\n",
                      (unsigned)MAX_SINGLE_IMAGE_BYTES);
        return ASSET_DOWNLOAD_TOO_LARGE;
    }

    // Validate image magic bytes (PNG, JPEG, BMP only; discard WebP/HTML error pages)
    bool validMagic = (headerMagic[0] == 0x89 && headerMagic[1] == 'P' && headerMagic[2] == 'N' && headerMagic[3] == 'G') ||
                      (headerMagic[0] == 0xFF && headerMagic[1] == 0xD8) ||
                      (headerMagic[0] == 'B' && headerMagic[1] == 'M');

    if (totalWritten > 512 && validMagic) {
        storage.atomicRename(tempPath, assetPath);
        Serial.printf("[DirectRSS] Downloaded image asset %u (%u bytes)\n", assetId, (unsigned)totalWritten);
        return ASSET_DOWNLOAD_OK;
    } else {
        if (totalWritten > 512 && !validMagic) {
            Serial.printf("[DirectRSS] Discarded unsupported image format (magic=%02X %02X %02X %02X)\n",
                          headerMagic[0], headerMagic[1], headerMagic[2], headerMagic[3]);
        }
        storage.deleteFile(tempPath);
        return ASSET_DOWNLOAD_FAILED;
    }
}

bool DirectRssEngine::parseAndProcessFeed(const DirectFeedItem& feed, const char* xmlData, size_t xmlLen,
                                          std::vector<ManifestItemBrief>& outManifestItems,
                                          SyncProgressCallback cb, int feedIdx, int totalFeeds) {
    if (!xmlData || xmlLen < 50) return false;

    // Detect format: RSS 2.0 (<item>) vs Atom (<entry>)
    bool isAtom = (strstr(xmlData, "<entry") != nullptr);
    const char* itemTag = isAtom ? "<entry" : "<item";
    const char* itemEndTag = isAtom ? "</entry>" : "</item>";

    int count = 0;
    const char* cursor = xmlData;
    StorageManager& storage = StorageManager::getInstance();

    while (count < _settings.max_articles_per_feed) {
        const char* pItem = strstr(cursor, itemTag);
        if (!pItem) break;

        const char* pEnd = strstr(pItem, itemEndTag);
        if (!pEnd) break;

        size_t itemLength = (pEnd + strlen(itemEndTag)) - pItem;
        String itemXml;
        itemXml.concat(pItem, itemLength);

        // Advance cursor
        cursor = pEnd + strlen(itemEndTag);

        // 1. Extract Title
        String title = extractTagValue(itemXml.c_str(), "<title>", "</title>");
        if (title.length() == 0) {
            title = extractTagValue(itemXml.c_str(), "<title", "</title>");
            int closeBracket = title.indexOf('>');
            if (closeBracket >= 0) title = title.substring(closeBracket + 1);
        }
        title = decodeHtmlEntities(title);

        // 2. Extract Link
        String link;
        if (isAtom) {
            int linkPos = itemXml.indexOf("<link");
            if (linkPos >= 0) {
                int hrefPos = itemXml.indexOf("href=", linkPos);
                if (hrefPos >= 0) {
                    char q = itemXml[hrefPos + 5];
                    int hEnd = itemXml.indexOf(q, hrefPos + 6);
                    if (hEnd > hrefPos + 6) link = itemXml.substring(hrefPos + 6, hEnd);
                }
            }
        } else {
            link = extractTagValue(itemXml.c_str(), "<link>", "</link>");
        }

        // 3. Extract Published Date
        String publishedAt;
        if (isAtom) {
            publishedAt = extractTagValue(itemXml.c_str(), "<published>", "</published>");
            if (publishedAt.length() == 0) publishedAt = extractTagValue(itemXml.c_str(), "<updated>", "</updated>");
        } else {
            publishedAt = extractTagValue(itemXml.c_str(), "<pubDate>", "</pubDate>");
        }

        // 4. Extract Content or Summary
        String contentHtml = extractTagValue(itemXml.c_str(), "<content:encoded>", "</content:encoded>");
        if (contentHtml.length() == 0) {
            contentHtml = extractTagValue(itemXml.c_str(), "<content", "</content>");
            int cbIdx = contentHtml.indexOf('>');
            if (cbIdx >= 0) contentHtml = contentHtml.substring(cbIdx + 1);
        }
        if (contentHtml.length() == 0) {
            contentHtml = extractTagValue(itemXml.c_str(), "<description>", "</description>");
        }
        if (contentHtml.length() == 0) {
            contentHtml = extractTagValue(itemXml.c_str(), "<summary>", "</summary>");
        }

        if (title.length() == 0 && contentHtml.length() == 0) {
            continue;
        }

        uint32_t articleId = generateArticleId(feed.feed_id, (link.length() > 0 ? link : title));

        // Filter out articles already READ or DISMISSED (unless saved)
        const PendingStateItem* pending = PendingStateManager::getInstance().findItemConst(articleId);
        if (pending && (pending->state == "READ" || pending->state == "DISMISSED") && !pending->is_saved) {
            continue;
        }

        // Deduplicate within current sync cycle
        bool alreadyAdded = false;
        for (const auto& existing : outManifestItems) {
            if (existing.article_id == articleId) {
                alreadyAdded = true;
                break;
            }
        }
        if (alreadyAdded) continue;

        // 5. Parse HTML into ordered text + image blocks
        std::vector<DirectParsedBlock> parsedBlocks;
        parseHtmlBlocks(contentHtml, parsedBlocks);

        // Also check RSS <enclosure> / <media:content> cover image
        String enclosureImg = extractEnclosureImageUrl(itemXml);
        if (enclosureImg.length() > 0) {
            bool alreadyInBlocks = false;
            for (const auto& blk : parsedBlocks) {
                if (blk.is_image && blk.content == enclosureImg) {
                    alreadyInBlocks = true;
                    break;
                }
            }
            if (!alreadyInBlocks) {
                DirectParsedBlock encBlk;
                encBlk.is_image = true;
                encBlk.content = enclosureImg;
                parsedBlocks.insert(parsedBlocks.begin(), encBlk);
            }
        }

        // 6. Download ALL inline & cover images without per-article count cap
        uint32_t coverAssetId = 0;
        int imgDownloaded = 0;
        int imgOversized = 0;
        int totalChars = 0;

        SpiRamJsonAllocator psramAlloc;
        JsonDocument artDoc(&psramAlloc);
        artDoc["id"] = articleId;
        artDoc["article_id"] = articleId;
        artDoc["feed_id"] = feed.feed_id;
        artDoc["feed_title"] = feed.title;
        artDoc["source_name"] = feed.title;
        artDoc["title"] = title;
        artDoc["published_at"] = publishedAt;

        JsonArray blocks = artDoc["content_blocks"].to<JsonArray>();
        int paragraphCount = 0;

        for (const auto& blk : parsedBlocks) {
            if (blk.is_image) {
                if (_settings.download_images) {
                    uint32_t assetId = generateAssetId(articleId, blk.content);
                    size_t detectedBytes = 0;
                    AssetDownloadStatus dlStatus = downloadAsset(assetId, blk.content, &detectedBytes);
                    if (dlStatus == ASSET_DOWNLOAD_OK) {
                        JsonObject imgBlock = blocks.add<JsonObject>();
                        imgBlock["type"] = "image";
                        imgBlock["asset_id"] = assetId;
                        imgBlock["caption"] = "";
                        if (coverAssetId == 0) {
                            coverAssetId = assetId;
                        }
                        imgDownloaded++;
                    } else if (dlStatus == ASSET_DOWNLOAD_TOO_LARGE) {
                        // Place an inline note right at the original image position
                        JsonObject imgBlock = blocks.add<JsonObject>();
                        imgBlock["type"] = "image";
                        imgBlock["asset_id"] = 0;
                        char noteBuf[96];
                        float limitMb = (float)MAX_SINGLE_IMAGE_BYTES / (1024.0f * 1024.0f);
                        if (detectedBytes > MAX_SINGLE_IMAGE_BYTES) {
                            float actualMb = (float)detectedBytes / (1024.0f * 1024.0f);
                            snprintf(noteBuf, sizeof(noteBuf), "原图过大已跳过 (%.1f MB，超出 %.0f MB 上限)", actualMb, limitMb);
                        } else {
                            snprintf(noteBuf, sizeof(noteBuf), "原图过大已跳过 (超出 %.0f MB 上限)", limitMb);
                        }
                        imgBlock["caption"] = String(noteBuf);
                        imgOversized++;
                    }
                }
            } else {
                JsonObject pBlock = blocks.add<JsonObject>();
                pBlock["type"] = "paragraph";
                pBlock["text"] = blk.content;
                totalChars += blk.content.length();
                paragraphCount++;
            }
        }

        if (paragraphCount == 0) {
            JsonObject pBlock = blocks.add<JsonObject>();
            pBlock["type"] = "paragraph";
            pBlock["text"] = title;
            totalChars = title.length();
        }

        int readingMinutes = max(1, (totalChars / 400) + 1);
        artDoc["word_count"] = totalChars;
        artDoc["estimated_reading_minutes"] = readingMinutes;

        String artPath = storage.getArticlePath(articleId);
        storage.atomicWriteJson(artPath, artDoc);

        // 7. Collect Manifest Item
        ManifestItemBrief item;
        item.article_id = articleId;
        item.feed_id = feed.feed_id;
        item.feed_title = feed.title;
        item.title = title;
        item.estimated_reading_minutes = readingMinutes;
        item.published_at = publishedAt;
        item.cover_asset_id = coverAssetId;
        outManifestItems.push_back(item);

        count++;
        Serial.printf("[DirectRSS]   + [%d/%d] [%s] %s (%d min, imgs=%d, oversized=%d)\n",
                      count, _settings.max_articles_per_feed, feed.title.c_str(),
                      title.c_str(), readingMinutes, imgDownloaded, imgOversized);
    }

    return (count > 0);
}

void DirectRssEngine::cleanupUnusedCache(const std::vector<ManifestItemBrief>& keptArticles) {
    StorageManager& storage = StorageManager::getInstance();

    std::vector<String> keepArticleFiles;
    std::set<uint32_t> keepAssetIds;
    keepArticleFiles.reserve(keptArticles.size());

    for (const auto& item : keptArticles) {
        keepArticleFiles.push_back(String(item.article_id) + ".json");
        if (item.cover_asset_id > 0) {
            keepAssetIds.insert(item.cover_asset_id);
        }

        // Inspect saved article JSON to preserve ALL inline images referenced by kept articles
        String artPath = storage.getArticlePath(item.article_id);
        File f = storage.openFile(artPath, FILE_READ);
        if (f) {
            SpiRamJsonAllocator alloc;
            JsonDocument doc(&alloc);
            if (!deserializeJson(doc, f)) {
                JsonArray blocks = doc["content_blocks"].as<JsonArray>();
                for (JsonObject b : blocks) {
                    uint32_t aid = b["asset_id"] | 0;
                    if (aid > 0) {
                        keepAssetIds.insert(aid);
                    }
                }
            }
            f.close();
        }
    }

    std::vector<String> keepAssetFiles;
    keepAssetFiles.reserve(keepAssetIds.size());
    for (uint32_t aid : keepAssetIds) {
        keepAssetFiles.push_back(String(aid) + ".bin");
    }

    storage.cleanupTempFiles(StorageManager::DIR_ARTICLES);
    storage.cleanupTempFiles(StorageManager::DIR_ASSETS);
    storage.cleanupTempFiles(StorageManager::DIR_MANIFEST);

    size_t removedArts = storage.cleanOldFiles(StorageManager::DIR_ARTICLES, keepArticleFiles);
    size_t removedAssets = storage.cleanOldFiles(StorageManager::DIR_ASSETS, keepAssetFiles);
    if (removedArts > 0 || removedAssets > 0) {
        Serial.printf("[DirectRSS] Cache GC: removed %u read/expired article(s) and %u unused image(s).\n",
                      (unsigned)removedArts, (unsigned)removedAssets);
    }
}

bool DirectRssEngine::runDirectSyncCycle(SyncProgressCallback cb, bool silentMode) {
    HAL& hal = HAL::getInstance();
    if (!silentMode) {
        hal.setLedPattern(LED_PATTERN_SYNCING);
    }

    StorageManager& storage = StorageManager::getInstance();
    if (!storage.ensureMounted()) {
        _lastError = "MicroSD card not mounted.";
        if (cb) cb(SYNC_FAILED, 0, 0, _lastError);
        Serial.printf("[DirectRSS] 错误: %s\n", _lastError.c_str());
        Serial.flush();
        return false;
    }

    loadFeedsConfig();

    int totalFeeds = _settings.feeds.size();
    Serial.println("\n==================================================");
    Serial.printf("  [DirectRSS] 开始独立原生抓取公网 RSS 刊期 (silent=%d)...\n", silentMode ? 1 : 0);
    Serial.printf("  订阅源: %d 个 | 每源上限: %d 篇 | 插图: 完整抓取 (单图<=3MB) | 总缓存上限: %d 篇\n",
                  totalFeeds, _settings.max_articles_per_feed, _settings.max_total_cached_articles);
    Serial.println("==================================================");
    Serial.flush();

    if (_settings.feeds.empty()) {
        _lastError = "未配置任何 RSS 订阅源 (/paperfeed/config/feeds.json)";
        if (cb) cb(SYNC_FAILED, 0, 0, _lastError);
        Serial.printf("[DirectRSS] 错误: %s\n", _lastError.c_str());
        Serial.flush();
        return false;
    }

    // Load previous manifest BEFORE syncing so we can preserve all unread/saved articles
    MagazineCatalog oldCatalog;
    bool hasOldCatalog = storage.loadManifest(oldCatalog);

    // Step 1: Connect Wi-Fi (Multi-WiFi auto-select; fast-fail if silentMode and no saved AP in range)
    if (!connectWiFi(cb, silentMode)) {
        if (cb) cb(SYNC_FAILED, 0, 0, _lastError);
        Serial.printf("[DirectRSS] Wi-Fi 连接失败: %s\n", _lastError.c_str());
        Serial.flush();
        return false;
    }

    std::vector<ManifestItemBrief> fetchedArticles;
    int successfulFeeds = 0;

    // Step 2: Fetch and Parse each Feed
    for (int i = 0; i < totalFeeds; i++) {
        const auto& feed = _settings.feeds[i];
        String detailMsg = "抓取订阅源 (" + String(i + 1) + "/" + String(totalFeeds) + "): " + feed.title;
        if (cb) cb(SYNC_FETCHING_MANIFEST, i + 1, totalFeeds, detailMsg);

        char* xmlBuf = nullptr;
        size_t xmlLen = 0;
        bool fetchOk = fetchFeedContent(feed.url, xmlBuf, xmlLen);

        if (fetchOk && xmlBuf) {
            successfulFeeds++;
            parseAndProcessFeed(feed, xmlBuf, xmlLen, fetchedArticles, cb, i + 1, totalFeeds);
            heap_caps_free(xmlBuf);
            xmlBuf = nullptr;
        } else {
            Serial.printf("[DirectRSS] Failed to fetch feed: %s (%s)\n", feed.title.c_str(), feed.url.c_str());
            Serial.flush();
            if (xmlBuf) heap_caps_free(xmlBuf);
        }
    }

    // Write NTP time into external hardware RTC before turning off Wi-Fi
    syncHardwareRtcFromNtp();
    disconnectWiFi();

    // Merge newly fetched articles with previously cached UNREAD / IN_PROGRESS / SAVED articles
    std::vector<ManifestItemBrief> mergedArticles;
    std::set<uint32_t> seenIds;

    for (const auto& a : fetchedArticles) {
        if ((int)mergedArticles.size() >= _settings.max_total_cached_articles) break;
        if (seenIds.insert(a.article_id).second) {
            mergedArticles.push_back(a);
        }
    }

    int preservedUnreadCount = 0;
    if (hasOldCatalog) {
        PendingStateManager& pendingMgr = PendingStateManager::getInstance();
        for (const auto& oldArt : oldCatalog.articles) {
            if ((int)mergedArticles.size() >= _settings.max_total_cached_articles) break;
            if (seenIds.count(oldArt.article_id) > 0) continue;

            const PendingStateItem* st = pendingMgr.findItemConst(oldArt.article_id);
            bool isReadOrDismissed = (st && (st->state == "READ" || st->state == "DISMISSED") && !st->is_saved);
            if (isReadOrDismissed) continue;

            // Keep only if the article JSON file still exists on SD
            if (storage.fileExists(storage.getArticlePath(oldArt.article_id))) {
                seenIds.insert(oldArt.article_id);
                mergedArticles.push_back(oldArt);
                preservedUnreadCount++;
            }
        }
    }

    // If all network fetches failed and nothing new was fetched, report error without wiping old manifest
    if (successfulFeeds == 0 && fetchedArticles.empty()) {
        _lastError = "未能从订阅源获取到任何新文章";
        if (cb) cb(SYNC_FAILED, 0, 0, _lastError);
        Serial.printf("[DirectRSS] 同步失败: %s (已保留本地 %d 篇未读文章)\n",
                      _lastError.c_str(), preservedUnreadCount);
        Serial.flush();
        return false;
    }

    if (mergedArticles.empty()) {
        _lastError = "当前没有可阅读的新文章或未读文章";
        if (cb) cb(SYNC_FAILED, 0, 0, _lastError);
        Serial.printf("[DirectRSS] 同步完成但无未读文章: %s\n", _lastError.c_str());
        Serial.flush();
        return false;
    }

    // Step 3: Build & Commit Manifest using PSRAM Allocator (supports 100+ articles safely)
    if (cb) cb(SYNC_ATOMIC_COMMITTING, mergedArticles.size(), mergedArticles.size(), "正在组装并保存刊期索引...");

    SpiRamJsonAllocator psramAlloc;
    JsonDocument manifestDoc(&psramAlloc);

    DateTimeInfo rtc = hal.getRTCDateTime();
    char verBuf[64];
    char isoBuf[64];
    if (rtc.valid) {
        snprintf(verBuf, sizeof(verBuf), "direct-%04u%02u%02u-%02u%02u%02u",
                 rtc.year, rtc.month, rtc.day, rtc.hour, rtc.minute, rtc.second);
        snprintf(isoBuf, sizeof(isoBuf), "%04u-%02u-%02uT%02u:%02u:%02u",
                 rtc.year, rtc.month, rtc.day, rtc.hour, rtc.minute, rtc.second);
    } else {
        time_t now = time(nullptr);
        struct tm tmNow;
        localtime_r(&now, &tmNow);
        strftime(verBuf, sizeof(verBuf), "direct-%Y%m%d-%H%M%S", &tmNow);
        strftime(isoBuf, sizeof(isoBuf), "%Y-%m-%dT%H:%M:%S", &tmNow);
    }
    manifestDoc["manifest_version"] = String(verBuf);
    manifestDoc["updated_at"] = String(isoBuf);

    JsonArray artArr = manifestDoc["articles"].to<JsonArray>();
    for (const auto& a : mergedArticles) {
        JsonObject o = artArr.add<JsonObject>();
        o["article_id"] = a.article_id;
        o["feed_id"] = a.feed_id;
        o["feed_title"] = a.feed_title;
        o["title"] = a.title;
        o["estimated_reading_minutes"] = a.estimated_reading_minutes;
        o["published_at"] = a.published_at;

        JsonArray assets = o["assets"].to<JsonArray>();
        if (a.cover_asset_id > 0) {
            JsonObject cov = assets.add<JsonObject>();
            cov["asset_id"] = a.cover_asset_id;
            cov["asset_type"] = "cover";
            cov["url"] = storage.getAssetPath(a.cover_asset_id);
        }
    }

    bool saveOk = storage.saveManifestDoc(manifestDoc);
    if (!saveOk) {
        _lastError = "写入 manifest.json 失败";
        if (cb) cb(SYNC_FAILED, 0, 0, _lastError);
        Serial.printf("[DirectRSS] 错误: %s\n", _lastError.c_str());
        Serial.flush();
        return false;
    }

    // Step 4: Clean up read/expired articles and orphan images to keep SD storage tidy
    cleanupUnusedCache(mergedArticles);

    Serial.printf("\n[DirectRSS] 独立抓取完成！新抓取: %u 篇 | 保留未读: %d 篇 | 刊期总计: %u 篇\n",
                  (unsigned)fetchedArticles.size(), preservedUnreadCount, (unsigned)mergedArticles.size());
    Serial.flush();

    if (cb) cb(SYNC_COMPLETED, mergedArticles.size(), mergedArticles.size(), "直连 RSS 离线更新完成！");
    return true;
}
