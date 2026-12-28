#include "ApiClient.h"
#include "StorageManager.h"
#include "ArticleModel.h"
#include <algorithm>

ApiClient& ApiClient::getInstance() {
    static ApiClient instance;
    return instance;
}

bool ApiClient::connectWiFi(const String& ssid, const String& password, uint32_t timeoutMs) {
    if (WiFi.status() == WL_CONNECTED && WiFi.SSID() == ssid) {
        return true;
    }

    Serial.printf("[ApiClient] Connecting to Wi-Fi '%s'...\n", ssid.c_str());
    WiFi.mode(WIFI_STA);
    WiFi.disconnect(true);
    delay(80);
    if (password.length() > 0) {
        WiFi.begin(ssid.c_str(), password.c_str());
    } else {
        WiFi.begin(ssid.c_str());
    }

    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && (millis() - start) < timeoutMs) {
        delay(200);
    }

    if (WiFi.status() == WL_CONNECTED) {
        Serial.printf("[ApiClient] Wi-Fi connected to '%s'! IP: %s, RSSI: %d dBm\n",
                      ssid.c_str(), WiFi.localIP().toString().c_str(), WiFi.RSSI());
        return true;
    } else {
        Serial.printf("[ApiClient] Wi-Fi '%s' connection timed out (status: %d).\n", ssid.c_str(), WiFi.status());
        WiFi.disconnect(true);
        return false;
    }
}

bool ApiClient::connectBestWiFi(const std::vector<WifiCredential>& networks, uint32_t timeoutMs,
                                String* outConnectedSsid, bool fastFailOnNoScanMatch) {
    if (WiFi.status() == WL_CONNECTED) {
        if (outConnectedSsid) *outConnectedSsid = WiFi.SSID();
        return true;
    }

    if (networks.empty()) {
        Serial.println("[ApiClient] No saved Wi-Fi networks configured.");
        return false;
    }

    // Fast path for interactive sync with only 1 saved network -> connect directly without scan overhead.
    // For silent background sync (fastFailOnNoScanMatch=true), always scan first so we abort in ~2s if out of range!
    if (networks.size() == 1 && !fastFailOnNoScanMatch) {
        if (connectWiFi(networks[0].ssid, networks[0].password, timeoutMs)) {
            if (outConnectedSsid) *outConnectedSsid = networks[0].ssid;
            return true;
        }
        WiFi.mode(WIFI_OFF);
        return false;
    }

    Serial.printf("[ApiClient] Multi-WiFi: scanning environment against %u saved networks (fastFail=%d)...\n",
                  (unsigned)networks.size(), fastFailOnNoScanMatch ? 1 : 0);
    WiFi.mode(WIFI_STA);
    WiFi.disconnect(true);
    delay(80);

    int scanCount = WiFi.scanNetworks(false, false);

    struct MatchedWifi {
        size_t credIndex;
        int32_t rssi;
    };
    std::vector<MatchedWifi> candidates;

    if (scanCount > 0) {
        for (int i = 0; i < scanCount; i++) {
            String foundSsid = WiFi.SSID(i);
            int32_t rssi = WiFi.RSSI(i);
            for (size_t c = 0; c < networks.size(); c++) {
                if (networks[c].ssid == foundSsid) {
                    bool updated = false;
                    for (auto& cand : candidates) {
                        if (cand.credIndex == c) {
                            if (rssi > cand.rssi) cand.rssi = rssi;
                            updated = true;
                            break;
                        }
                    }
                    if (!updated) {
                        candidates.push_back({c, rssi});
                    }
                    break;
                }
            }
        }
    }
    WiFi.scanDelete();

    // Sort matched networks by strongest RSSI first
    std::sort(candidates.begin(), candidates.end(), [](const MatchedWifi& a, const MatchedWifi& b) {
        return a.rssi > b.rssi;
    });

    uint32_t perAttemptTimeout = std::max<uint32_t>(6000UL, std::min<uint32_t>(timeoutMs, 12000UL));

    if (!candidates.empty()) {
        Serial.printf("[ApiClient] Multi-WiFi: found %u matching AP(s) in range.\n", (unsigned)candidates.size());
        for (const auto& cand : candidates) {
            const auto& cred = networks[cand.credIndex];
            Serial.printf("[ApiClient] Trying matched Wi-Fi '%s' (RSSI: %d dBm)...\n",
                          cred.ssid.c_str(), (int)cand.rssi);
            if (connectWiFi(cred.ssid, cred.password, perAttemptTimeout)) {
                if (outConnectedSsid) *outConnectedSsid = cred.ssid;
                return true;
            }
        }
    } else if (fastFailOnNoScanMatch) {
        // Silent background mode: no saved Wi-Fi in range -> power off RF immediately to save battery
        Serial.println("[ApiClient] Silent AutoSync: no saved Wi-Fi found in scan -> aborting immediately.");
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        return false;
    } else {
        Serial.println("[ApiClient] Multi-WiFi: no saved SSID found in scan (hidden AP or out of range), trying fallback order...");
    }

    if (!fastFailOnNoScanMatch) {
        // Interactive fallback: try up to 3 saved networks directly (handles hidden SSIDs or transient scan misses)
        size_t fallbackLimit = std::min<size_t>(networks.size(), 3);
        for (size_t i = 0; i < fallbackLimit; i++) {
            bool alreadyTried = false;
            for (const auto& cand : candidates) {
                if (cand.credIndex == i) {
                    alreadyTried = true;
                    break;
                }
            }
            if (alreadyTried) continue;

            if (connectWiFi(networks[i].ssid, networks[i].password, 7000UL)) {
                if (outConnectedSsid) *outConnectedSsid = networks[i].ssid;
                return true;
            }
        }
    }

    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    return false;
}

void ApiClient::disconnectWiFi() {
    endDownloadSession();
    Serial.println("[ApiClient] Disconnecting Wi-Fi and powering off RF radio...");
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
}

void ApiClient::endDownloadSession() {
    if (_dlHttpReuseInit) {
        _dlHttp.end();
        _dlHttpReuseInit = false;
    }
}

bool ApiClient::isWiFiConnected() {
    return WiFi.status() == WL_CONNECTED;
}

int ApiClient::getRSSI() {
    return WiFi.RSSI();
}

void ApiClient::setStandardHeaders(HTTPClient& http, const String& token) {
    http.addHeader("Content-Type", "application/json");
    http.addHeader("User-Agent", "PaperFeed-PaperColor/0.1.0");
    http.addHeader("X-API-Version", "v1");
    if (token.length() > 0) {
        http.addHeader("X-Device-Token", token);
    }
}

bool ApiClient::pair(const String& serverUrl, const String& uid, const String& pairingCode, PairResult& out) {
    HTTPClient http;
    String url = serverUrl + "/api/v1/device/pair";
    http.begin(_wifiClient, url);
    http.setTimeout(15000);
    setStandardHeaders(http, "");

    JsonDocument doc;
    doc["device_uid"] = uid;
    doc["pairing_code"] = pairingCode;
    doc["name"] = "M5Stack PaperColor";

    String reqBody;
    serializeJson(doc, reqBody);

    int httpCode = http.POST(reqBody);
    if (httpCode != 200) {
        out.success = false;
        out.error_message = String("HTTP ") + httpCode + ": " + http.getString();
        http.end();
        return false;
    }

    String respStr = http.getString();
    http.end();

    JsonDocument respDoc;
    DeserializationError err = deserializeJson(respDoc, respStr);
    if (err) {
        out.success = false;
        out.error_message = "JSON parse error: " + String(err.c_str());
        return false;
    }

    out.success = true;
    out.device_id = respDoc["device_id"] | 0;
    out.device_uid = respDoc["device_uid"] | "";
    out.device_token = respDoc["device_token"] | "";
    out.pairing_status = respDoc["pairing_status"] | "";
    return true;
}

bool ApiClient::bootstrap(const String& serverUrl, const String& token, const String& clientVersion, BootstrapResult& out) {
    HTTPClient http;
    String url = serverUrl + "/api/v1/device/bootstrap";
    if (clientVersion.length() > 0) {
        url += "?client_version=" + clientVersion;
    }

    http.begin(_wifiClient, url);
    http.setTimeout(15000);
    setStandardHeaders(http, token);

    int httpCode = http.GET();
    if (httpCode != 200) {
        out.success = false;
        out.error_message = String("HTTP ") + httpCode + ": " + http.getString();
        http.end();
        return false;
    }

    String respStr = http.getString();
    http.end();

    JsonDocument respDoc;
    DeserializationError err = deserializeJson(respDoc, respStr);
    if (err) {
        out.success = false;
        out.error_message = "JSON parse error: " + String(err.c_str());
        return false;
    }

    out.success = true;
    out.server_time = respDoc["server_time"] | "";
    out.session_token = respDoc["session_token"] | "";
    out.latest_manifest_version = respDoc["latest_manifest_version"] | "";
    out.has_incremental_update = respDoc["has_incremental_update"] | false;
    if (respDoc["configuration"].is<JsonObject>()) {
        out.poll_interval_seconds = respDoc["configuration"]["poll_interval_seconds"] | 1800;
        out.wifi_timeout_seconds = respDoc["configuration"]["wifi_timeout_seconds"] | 45;
    }
    return true;
}

bool ApiClient::getManifest(const String& serverUrl, const String& token, const String& sessionToken, const String& sinceVersion, ManifestResult& out) {
    HTTPClient http;
    String url = serverUrl + "/api/v1/device/manifest?session_token=" + sessionToken;
    if (sinceVersion.length() > 0) {
        url += "&since_version=" + sinceVersion;
    }

    http.begin(_wifiClient, url);
    http.setTimeout(25000);
    setStandardHeaders(http, token);

    int httpCode = http.GET();
    if (httpCode != 200) {
        out.success = false;
        out.error_message = String("HTTP ") + httpCode + ": " + http.getString();
        http.end();
        return false;
    }

    String respStr = http.getString();
    http.end();

    SpiRamJsonAllocator psramAlloc;
    JsonDocument respDoc(&psramAlloc);
    DeserializationError err = deserializeJson(respDoc, respStr);
    if (err) {
        out.success = false;
        out.error_message = "JSON parse error: " + String(err.c_str());
        return false;
    }

    out.success = true;
    out.session_token = respDoc["session_token"] | "";
    out.manifest_version = respDoc["manifest_version"] | "";
    out.is_incremental = respDoc["is_incremental"] | false;
    out.total_active_articles = respDoc["total_active_articles"] | 0;

    JsonArray itemsArr = respDoc["download_items"].as<JsonArray>();
    size_t totalAssetsParsed = 0;
    for (JsonObject artObj : itemsArr) {
        ManifestArticleItem item;
        item.article_id = artObj["article_id"] | 0;
        item.feed_id = artObj["feed_id"] | 0;
        item.feed_title = artObj["feed_title"] | "";
        item.title = artObj["title"] | "";
        item.content_hash = artObj["content_version"] | artObj["content_hash"] | "";
        item.byte_size = artObj["byte_size"] | 0;
        item.estimated_reading_minutes = artObj["estimated_reading_minutes"] | 1;
        item.published_at = artObj["published_at"] | "";

        JsonArray assetsArr = artObj["assets"].as<JsonArray>();
        for (JsonObject assetObj : assetsArr) {
            ManifestAssetItem asset;
            asset.asset_id = assetObj["asset_id"] | 0;
            asset.asset_type = assetObj["asset_type"] | "";
            asset.sha256 = assetObj["sha256"] | "";
            asset.byte_size = assetObj["byte_size"] | 0;
            asset.width = assetObj["width"] | 400;
            asset.height = assetObj["height"] | 600;
            item.assets.push_back(asset);
            totalAssetsParsed++;
        }
        out.download_items.push_back(item);
    }
    Serial.printf("[ApiClient] Manifest parsed successfully: %u articles, %u total assets.\n",
                  (unsigned)out.download_items.size(), (unsigned)totalAssetsParsed);

    JsonArray purgeArr = respDoc["purge_article_ids"].as<JsonArray>();
    for (JsonVariant idVar : purgeArr) {
        out.purge_article_ids.push_back(idVar.as<uint32_t>());
    }

    return true;
}

bool ApiClient::streamToFile(HTTPClient& http, const String& tempFilePath) {
    File f = SD.open(tempFilePath.c_str(), FILE_WRITE);
    if (!f) {
        Serial.printf("[ApiClient] Failed to open temp file for streaming: %s\n", tempFilePath.c_str());
        return false;
    }

    // Use HTTPClient::writeToStream so both Content-Length and Transfer-Encoding: chunked
    // terminate immediately on EOF/0-chunk and keep HTTP/1.1 Keep-Alive connections reusable.
    int written = http.writeToStream(&f);
    f.flush();
    f.close();

    if (written <= 0) {
        Serial.printf("[ApiClient] Stream write failed or empty (code=%d): %s\n", written, tempFilePath.c_str());
        SD.remove(tempFilePath.c_str());
        return false;
    }
    return true;
}

bool ApiClient::downloadArticle(const String& serverUrl, const String& token, uint32_t articleId, const String& tempFilePath, const String& expectedHash) {
    if (!_dlHttpReuseInit) {
        _dlHttp.setReuse(true);
        _dlHttpReuseInit = true;
    }
    String url = serverUrl + "/api/v1/articles/" + String(articleId);
    _dlHttp.begin(_wifiClient, url);
    _dlHttp.setTimeout(15000);
    setStandardHeaders(_dlHttp, token);

    int httpCode = _dlHttp.GET();
    if (httpCode != 200) {
        Serial.printf("[ApiClient] Failed to fetch article %u, code: %d\n", articleId, httpCode);
        _dlHttp.end();
        _dlHttpReuseInit = false;
        return false;
    }

    bool success = streamToFile(_dlHttp, tempFilePath);
    if (!success) {
        _dlHttp.end();
        _dlHttpReuseInit = false;
        return false;
    }
    size_t sz = StorageManager::getInstance().getFileSize(tempFilePath);
    if (sz < 20) {
        Serial.printf("[ApiClient] Downloaded article %u invalid size: %u bytes\n", articleId, (unsigned)sz);
        return false;
    }
    return true;
}

bool ApiClient::downloadAsset(const String& serverUrl, const String& token, uint32_t assetId, const String& tempFilePath, const String& expectedHash, size_t expectedSize) {
    if (!_dlHttpReuseInit) {
        _dlHttp.setReuse(true);
        _dlHttpReuseInit = true;
    }
    String url = serverUrl + "/api/v1/assets/" + String(assetId);
    _dlHttp.begin(_wifiClient, url);
    _dlHttp.setTimeout(25000);
    setStandardHeaders(_dlHttp, token);

    int httpCode = _dlHttp.GET();
    if (httpCode != 200 && httpCode != 206) {
        Serial.printf("[ApiClient] Failed to fetch asset %u, code: %d\n", assetId, httpCode);
        _dlHttp.end();
        _dlHttpReuseInit = false;
        return false;
    }

    bool success = streamToFile(_dlHttp, tempFilePath);
    if (!success) {
        _dlHttp.end();
        _dlHttpReuseInit = false;
        return false;
    }
    return StorageManager::getInstance().verifyFileIntegrity(tempFilePath, expectedHash, expectedSize);
}

bool ApiClient::uploadReadingStates(const String& serverUrl, const String& token, const String& payloadJson) {
    HTTPClient http;
    String url = serverUrl + "/api/v1/device/reading-state/batch";
    http.begin(_wifiClient, url);
    http.setTimeout(20000);
    setStandardHeaders(http, token);

    int httpCode = http.POST(payloadJson);
    http.end();
    return (httpCode == 200);
}

bool ApiClient::completeSync(const String& serverUrl, const String& token, const String& sessionToken, const String& appliedVersion, int itemsDownloaded) {
    HTTPClient http;
    String url = serverUrl + "/api/v1/device/sync/complete";
    http.begin(_wifiClient, url);
    http.setTimeout(15000);
    setStandardHeaders(http, token);

    JsonDocument doc;
    doc["session_token"] = sessionToken;
    doc["committed_manifest_version"] = appliedVersion;
    doc["downloaded_count"] = itemsDownloaded;

    String reqBody;
    serializeJson(doc, reqBody);

    int httpCode = http.POST(reqBody);
    http.end();
    return (httpCode == 200);
}

bool ApiClient::syncBooks(const String& serverUrl, const String& token) {
    HTTPClient http;
    String url = serverUrl + "/api/v1/books/list";
    http.begin(_wifiClient, url);
    http.setTimeout(15000);
    setStandardHeaders(http, token);

    int httpCode = http.GET();
    if (httpCode != 200) {
        Serial.printf("[ApiClient] Fetch books list failed, code: %d\n", httpCode);
        http.end();
        return false;
    }

    String resp = http.getString();
    http.end();

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, resp);
    if (err) {
        Serial.printf("[ApiClient] Parse books list JSON failed: %s\n", err.c_str());
        return false;
    }

    JsonArray booksArr = doc["books"].as<JsonArray>();
    StorageManager& storage = StorageManager::getInstance();
    storage.createDirectoryIfNotExists(StorageManager::DIR_BOOKS);

    for (JsonObject b : booksArr) {
        String fname = b["filename"] | "";
        size_t expectedSize = b["size"] | 0;
        if (fname.length() == 0) continue;

        String targetPath = String(StorageManager::DIR_BOOKS) + "/" + fname;
        String tmpPath = targetPath + ".tmp";

        // Check if file already exists with same size
        if (storage.fileExists(targetPath) && storage.getFileSize(targetPath) == expectedSize) {
            Serial.printf("[ApiClient] Book '%s' already up to date.\n", fname.c_str());
            continue;
        }

        Serial.printf("[ApiClient] Downloading new book from server: %s (%u bytes)...\n", fname.c_str(), (unsigned)expectedSize);

        HTTPClient dlHttp;
        String dlUrl = serverUrl + "/api/v1/books/download/" + fname;
        dlHttp.begin(_wifiClient, dlUrl);
        dlHttp.setTimeout(30000);
        setStandardHeaders(dlHttp, token);

        int dlCode = dlHttp.GET();
        if (dlCode == 200) {
            if (streamToFile(dlHttp, tmpPath)) {
                storage.atomicRename(tmpPath, targetPath);
                Serial.printf("[ApiClient] Book downloaded successfully: %s\n", fname.c_str());
            } else {
                Serial.printf("[ApiClient] Failed to stream book: %s\n", fname.c_str());
            }
        } else {
            Serial.printf("[ApiClient] Failed to download book '%s', code: %d\n", fname.c_str(), dlCode);
        }
        dlHttp.end();
    }

    return true;
}

