#pragma once

#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <ArduinoJson.h>
#include <vector>

struct MagazineCatalog;

class StorageManager {
public:
    static StorageManager& getInstance();

    // Initialize SD card filesystem and create required directory hierarchy
    // Hardware pins for M5Stack PaperColor: CLK=15, MISO=14, MOSI=13, CS=47
    bool init(int sck = 15, int miso = 14, int mosi = 13, int cs = 47);
    bool ensureMounted();
    void suspend();

    bool isMounted() const { return _mounted; }
    uint64_t getTotalBytes();
    uint64_t getUsedBytes();

    // Standard Paths
    static const char* DIR_ROOT;
    static const char* DIR_CONFIG;
    static const char* DIR_MANIFEST;
    static const char* DIR_ARTICLES;
    static const char* DIR_ASSETS;
    static const char* DIR_THUMBNAILS;
    static const char* DIR_CACHE;
    static const char* DIR_LOGS;
    static const char* DIR_BOOKS;
    static const char* DIR_PHOTOS;

    static const char* PATH_CONFIG;
    static const char* PATH_FEEDS_CONFIG;
    static const char* PATH_MANIFEST;
    static const char* PATH_MANIFEST_TMP;
    static const char* PATH_PENDING_STATES;
    static const char* PATH_LAST_SESSION;
    static const char* PATH_BOOKS_META;
    static const char* PATH_ACTIVE_PHOTO;

    // File Utilities
    bool fileExists(const String& path);
    size_t getFileSize(const String& path);
    bool deleteFile(const String& path);

    // Atomic write protocol
    bool atomicWrite(const String& finalPath, const uint8_t* data, size_t length);
    bool atomicWriteString(const String& finalPath, const String& content);
    bool atomicRename(const String& tempPath, const String& finalPath);

    // Read Helpers
    String readString(const String& path);
    bool readBinary(const String& path, uint8_t* buffer, size_t maxLen, size_t* outReadLen);

    // Checksum verification
    String computeFileSHA256(const String& path);
    bool verifyFileIntegrity(const String& path, const String& expectedSha256, size_t expectedSize = 0);

    // Article & Asset helpers
    String getArticlePath(uint32_t articleId);
    String getAssetPath(uint32_t assetId);
    String getArticleTempPath(uint32_t articleId);
    String getAssetTempPath(uint32_t assetId);

    bool saveManifest(const String& manifestJson);
    String readManifest();
    bool saveManifestDoc(const JsonDocument& doc);
    bool loadManifest(MagazineCatalog& outCatalog);

    File openFile(const String& path, const char* mode = FILE_READ);
    bool atomicWriteJson(const String& finalPath, const JsonDocument& doc, bool pretty = false);

    // Cache Aging and Reliability
    size_t cleanupTempFiles(const String& dirPath);
    size_t cleanOldFiles(const String& dirPath, const std::vector<String>& keepFilenames);
    bool createDirectoryIfNotExists(const char* path);

    // Photo Gallery Management
    std::vector<String> getPhotoFiles();
    String getActivePhoto();
    bool setActivePhoto(const String& filename);

private:
    StorageManager() = default;
    ~StorageManager() = default;
    StorageManager(const StorageManager&) = delete;
    StorageManager& operator=(const StorageManager&) = delete;

    bool _mounted = false;
    bool _directoriesVerified = false;
};

