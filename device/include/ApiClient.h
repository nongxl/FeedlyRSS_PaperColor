#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <vector>
#include "Config.h"

struct PairResult {
    bool success = false;
    int device_id = 0;
    String device_uid;
    String device_token;
    String pairing_status;
    String error_message;
};

struct BootstrapResult {
    bool success = false;
    String server_time;
    String session_token;
    String latest_manifest_version;
    bool has_incremental_update = false;
    uint32_t poll_interval_seconds = 1800;
    uint32_t wifi_timeout_seconds = 45;
    String error_message;
};

struct ManifestAssetItem {
    uint32_t asset_id = 0;
    String asset_type;
    String sha256;
    size_t byte_size = 0;
    int width = 400;
    int height = 600;
};

struct ManifestArticleItem {
    uint32_t article_id = 0;
    uint32_t feed_id = 0;
    String feed_title;
    String title;
    String content_hash;
    size_t byte_size = 0;
    int estimated_reading_minutes = 1;
    String published_at;
    std::vector<ManifestAssetItem> assets;
};

struct ManifestResult {
    bool success = false;
    String session_token;
    String manifest_version;
    bool is_incremental = false;
    int total_active_articles = 0;
    std::vector<ManifestArticleItem> download_items;
    std::vector<uint32_t> purge_article_ids;
    String error_message;
};

class ApiClient {
public:
    static ApiClient& getInstance();

    // Wi-Fi Management
    bool connectWiFi(const String& ssid, const String& password, uint32_t timeoutMs = 20000);
    bool connectBestWiFi(const std::vector<WifiCredential>& networks, uint32_t timeoutMs = 20000,
                         String* outConnectedSsid = nullptr, bool fastFailOnNoScanMatch = false);
    void disconnectWiFi();
    bool isWiFiConnected();
    int getRSSI();

    // Device API Calls
    bool pair(const String& serverUrl, const String& uid, const String& pairingCode, PairResult& out);
    bool bootstrap(const String& serverUrl, const String& token, const String& clientVersion, BootstrapResult& out);
    bool getManifest(const String& serverUrl, const String& token, const String& sessionToken, const String& sinceVersion, ManifestResult& out);
    bool downloadArticle(const String& serverUrl, const String& token, uint32_t articleId, const String& tempFilePath, const String& expectedHash);
    bool downloadAsset(const String& serverUrl, const String& token, uint32_t assetId, const String& tempFilePath, const String& expectedHash, size_t expectedSize);
    void endDownloadSession();
    bool uploadReadingStates(const String& serverUrl, const String& token, const String& payloadJson);
    bool completeSync(const String& serverUrl, const String& token, const String& sessionToken, const String& appliedVersion, int itemsDownloaded);
    bool syncBooks(const String& serverUrl, const String& token);

private:
    ApiClient() = default;
    ~ApiClient() = default;
    ApiClient(const ApiClient&) = delete;
    ApiClient& operator=(const ApiClient&) = delete;

    WiFiClient _wifiClient;
    HTTPClient _dlHttp;
    bool _dlHttpReuseInit = false;

    void setStandardHeaders(HTTPClient& http, const String& token);
    bool streamToFile(HTTPClient& http, const String& tempFilePath);
};

