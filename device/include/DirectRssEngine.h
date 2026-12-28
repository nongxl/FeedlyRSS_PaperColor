#pragma once

#include <Arduino.h>
#include <vector>
#include "Config.h"
#include "SyncEngine.h"
#include "ArticleModel.h"

struct DirectFeedItem {
    uint32_t feed_id = 0;
    String title;
    String url;

    DirectFeedItem() = default;
    DirectFeedItem(uint32_t id, const String& t, const String& u) : feed_id(id), title(t), url(u) {}
};

struct DirectRssSettings {
    int max_articles_per_feed = 15;
    int max_total_cached_articles = 100;
    bool download_images = true;
    uint32_t http_timeout_ms = 15000;
    std::vector<DirectFeedItem> feeds;
};

enum AssetDownloadStatus {
    ASSET_DOWNLOAD_OK = 0,
    ASSET_DOWNLOAD_TOO_LARGE,
    ASSET_DOWNLOAD_FAILED
};

struct DirectParsedBlock {
    bool is_image = false;
    String content; // paragraph text OR image URL
};

class DirectRssEngine {
public:
    static DirectRssEngine& getInstance();

    // Initialize & load feeds.json from SD (creates default if missing)
    bool init(const DeviceConfig& config);

    // Run the direct RSS fetching, parsing, cleaning, asset downloading & manifest generation cycle
    bool runDirectSyncCycle(SyncProgressCallback cb = nullptr, bool silentMode = false);

    String getLastError() const { return _lastError; }
    const DirectRssSettings& getSettings() const { return _settings; }

    // Helpers to reload or save feeds configuration
    bool loadFeedsConfig();
    bool saveFeedsConfig();
    void resetToDefaultFeeds();
    void setDeviceConfig(const DeviceConfig& config) { _deviceConfig = config; }
    void setMaxArticlesPerFeed(int count) {
        if (count < 1) count = 1;
        if (count > 50) count = 50;
        _settings.max_articles_per_feed = count;
        saveFeedsConfig();
    }
    void setMaxTotalCachedArticles(int count) {
        if (count < 20) count = 20;
        if (count > 300) count = 300;
        _settings.max_total_cached_articles = count;
        saveFeedsConfig();
    }

    static constexpr size_t MAX_SINGLE_IMAGE_BYTES = 3 * 1024 * 1024; // 3 MB per image

private:
    DirectRssEngine() = default;
    ~DirectRssEngine() = default;
    DirectRssEngine(const DirectRssEngine&) = delete;
    DirectRssEngine& operator=(const DirectRssEngine&) = delete;

    DeviceConfig _deviceConfig;
    DirectRssSettings _settings;
    String _lastError;

    // Internal pipeline steps
    bool connectWiFi(SyncProgressCallback cb, bool silentMode = false);
    void disconnectWiFi();
    void syncHardwareRtcFromNtp();

    bool fetchFeedContent(const String& url, char*& outBuf, size_t& outLen);
    bool parseAndProcessFeed(const DirectFeedItem& feed, const char* xmlData, size_t xmlLen,
                             std::vector<ManifestItemBrief>& outManifestItems,
                             SyncProgressCallback cb, int feedIdx, int totalFeeds);

    AssetDownloadStatus downloadAsset(uint32_t assetId, const String& imageUrl, size_t* outDetectedBytes = nullptr);
    void cleanupUnusedCache(const std::vector<ManifestItemBrief>& keptArticles);

    // Utilities
    static uint32_t generateArticleId(uint32_t feedId, const String& linkOrTitle);
    static uint32_t generateAssetId(uint32_t articleId, const String& imageUrl);
    static bool isSupportedImageUrl(const String& url);
    static String normalizeImageUrl(const String& url);
    static String extractImageAttrFromTag(const String& imgTag);
    static String extractEnclosureImageUrl(const String& itemXml);
    static void parseHtmlBlocks(const String& rawHtml, std::vector<DirectParsedBlock>& outBlocks);
    static String decodeHtmlEntities(const String& input);
    static String extractTagValue(const char* xml, const char* startTag, const char* endTag, size_t maxLen = 0);
};
