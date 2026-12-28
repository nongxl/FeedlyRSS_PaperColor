#include "StorageManager.h"
#include "ArticleModel.h"
#include "HAL.h"
#include <mbedtls/sha256.h>

const char* StorageManager::DIR_ROOT = "/paperfeed";
const char* StorageManager::DIR_CONFIG = "/paperfeed/config";
const char* StorageManager::DIR_MANIFEST = "/paperfeed/manifest";
const char* StorageManager::DIR_ARTICLES = "/paperfeed/articles";
const char* StorageManager::DIR_ASSETS = "/paperfeed/assets";
const char* StorageManager::DIR_THUMBNAILS = "/paperfeed/thumbnails";
const char* StorageManager::DIR_CACHE = "/paperfeed/cache";
const char* StorageManager::DIR_LOGS = "/paperfeed/logs";
const char* StorageManager::DIR_BOOKS = "/paperfeed/books";
const char* StorageManager::DIR_PHOTOS = "/paperfeed/photos";

const char* StorageManager::PATH_CONFIG = "/paperfeed/config/config.json";
const char* StorageManager::PATH_FEEDS_CONFIG = "/paperfeed/config/feeds.json";
const char* StorageManager::PATH_MANIFEST = "/paperfeed/manifest/manifest.json";
const char* StorageManager::PATH_MANIFEST_TMP = "/paperfeed/manifest/manifest.json.tmp";
const char* StorageManager::PATH_PENDING_STATES = "/paperfeed/cache/pending_states.json";
const char* StorageManager::PATH_LAST_SESSION = "/paperfeed/cache/last_session.json";
const char* StorageManager::PATH_BOOKS_META = "/paperfeed/books/books_meta.json";
const char* StorageManager::PATH_ACTIVE_PHOTO = "/paperfeed/config/active_photo.txt";

StorageManager& StorageManager::getInstance() {
    static StorageManager instance;
    return instance;
}

void StorageManager::suspend() {
    if (_mounted) {
        SD.end();
        _mounted = false;
    }
    HAL::getInstance().setSdCardPower(false);
}

bool StorageManager::ensureMounted() {
    if (_mounted) return true;
    return init();
}

bool StorageManager::createDirectoryIfNotExists(const char* path) {
    if (!ensureMounted()) return false;
    if (!SD.exists(path)) {
        if (!SD.mkdir(path)) {
            Serial.printf("[Storage] Failed to create directory: %s\n", path);
            return false;
        }
        Serial.printf("[Storage] Created directory: %s\n", path);
    }
    return true;
}

bool StorageManager::init(int sck, int miso, int mosi, int cs) {
    if (_mounted) return true;

    // Power on microSD rail if it was powered down during sleep
    HAL::getInstance().setSdCardPower(true);

    // Ensure CS pin is pulled HIGH before SPI start
    pinMode(cs, OUTPUT);
    digitalWrite(cs, HIGH);

    // Initialize SPI with dedicated pins
    SPI.begin(sck, miso, mosi, cs);

    // Mount SD card at 20MHz (high compatibility), fallback to 10MHz if needed
    if (!SD.begin(cs, SPI, 20000000)) {
        Serial.println("[Storage] 20MHz mount failed, trying 10MHz fallback...");
        if (!SD.begin(cs, SPI, 10000000)) {
            Serial.println("[Storage] Error: Failed to mount microSD card!");
            _mounted = false;
            return false;
        }
    }

    _mounted = true;

    RTC_DATA_ATTR static bool s_rtcDirsVerified = false;
    if (!_directoriesVerified && !s_rtcDirsVerified) {
        Serial.printf("[Storage] microSD mounted. Total: %llu MB\n",
                      getTotalBytes() / (1024 * 1024));

        // Ensure standard directory layout without formatting card (once per cold boot)
        createDirectoryIfNotExists(DIR_ROOT);
        createDirectoryIfNotExists(DIR_CONFIG);
        createDirectoryIfNotExists(DIR_MANIFEST);
        createDirectoryIfNotExists(DIR_ARTICLES);
        createDirectoryIfNotExists(DIR_ASSETS);
        createDirectoryIfNotExists(DIR_THUMBNAILS);
        createDirectoryIfNotExists(DIR_CACHE);
        createDirectoryIfNotExists(DIR_LOGS);
        createDirectoryIfNotExists(DIR_BOOKS);
        createDirectoryIfNotExists(DIR_PHOTOS);
        s_rtcDirsVerified = true;
    }
    _directoriesVerified = true;

    return true;
}

uint64_t StorageManager::getTotalBytes() {
    if (!ensureMounted()) return 0;
    return SD.totalBytes();
}

uint64_t StorageManager::getUsedBytes() {
    if (!ensureMounted()) return 0;
    return SD.usedBytes();
}

bool StorageManager::fileExists(const String& path) {
    if (!ensureMounted()) return false;
    return SD.exists(path.c_str());
}

size_t StorageManager::getFileSize(const String& path) {
    if (!ensureMounted()) return 0;
    if (!SD.exists(path.c_str())) return 0;
    File f = SD.open(path.c_str(), FILE_READ);
    if (!f) return 0;
    size_t sz = f.size();
    f.close();
    return sz;
}

bool StorageManager::deleteFile(const String& path) {
    if (!ensureMounted()) return false;
    if (SD.exists(path.c_str())) {
        return SD.remove(path.c_str());
    }
    return true;
}

bool StorageManager::atomicRename(const String& tempPath, const String& finalPath) {
    if (!ensureMounted()) return false;
    if (!SD.exists(tempPath.c_str())) {
        Serial.printf("[Storage] atomicRename failed: temp file does not exist: %s\n", tempPath.c_str());
        return false;
    }
    // Delete target if it exists, ensuring atomic swap on FAT32
    if (SD.exists(finalPath.c_str())) {
        SD.remove(finalPath.c_str());
    }
    bool success = SD.rename(tempPath.c_str(), finalPath.c_str());
    if (!success) {
        Serial.printf("[Storage] atomicRename failed from %s to %s\n", tempPath.c_str(), finalPath.c_str());
    }
    return success;
}

bool StorageManager::atomicWrite(const String& finalPath, const uint8_t* data, size_t length) {
    if (!ensureMounted()) return false;
    String tmpPath = finalPath + ".tmp";
    File f = SD.open(tmpPath.c_str(), FILE_WRITE);
    if (!f) {
        Serial.printf("[Storage] Failed to open temp file for writing: %s\n", tmpPath.c_str());
        return false;
    }
    size_t written = f.write(data, length);
    f.flush();
    f.close();

    if (written != length) {
        Serial.printf("[Storage] Incomplete write: %u of %u bytes\n", (unsigned)written, (unsigned)length);
        SD.remove(tmpPath.c_str());
        return false;
    }
    return atomicRename(tmpPath, finalPath);
}

bool StorageManager::atomicWriteString(const String& finalPath, const String& content) {
    return atomicWrite(finalPath, (const uint8_t*)content.c_str(), content.length());
}

String StorageManager::readString(const String& path) {
    if (!ensureMounted()) return "";
    if (!SD.exists(path.c_str())) return "";
    File f = SD.open(path.c_str(), FILE_READ);
    if (!f) return "";
    size_t sz = f.size();
    if (sz == 0) {
        f.close();
        return "";
    }
    // High-speed block read directly into contiguous buffer
    char* buf = (char*)heap_caps_malloc(sz + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) buf = (char*)malloc(sz + 1);
    if (!buf) {
        // Fallback to stream read if alloc fails
        String content = f.readString();
        f.close();
        return content;
    }
    size_t totalRead = 0;
    while (totalRead < sz && f.available()) {
        size_t toRead = std::min((size_t)4096, sz - totalRead);
        size_t n = f.read((uint8_t*)buf + totalRead, toRead);
        if (n == 0) break;
        totalRead += n;
    }
    buf[totalRead] = '\0';
    f.close();

    String content(buf);
    free(buf);
    return content;
}

bool StorageManager::readBinary(const String& path, uint8_t* buffer, size_t maxLen, size_t* outReadLen) {
    if (!buffer || !ensureMounted()) return false;
    if (!SD.exists(path.c_str())) return false;
    File f = SD.open(path.c_str(), FILE_READ);
    if (!f) return false;
    size_t r = f.read(buffer, maxLen);
    f.close();
    if (outReadLen) *outReadLen = r;
    return true;
}

String StorageManager::computeFileSHA256(const String& path) {
    if (!ensureMounted()) return "";
    if (!SD.exists(path.c_str())) return "";
    File f = SD.open(path.c_str(), FILE_READ);
    if (!f) return "";

    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0); // 0 for SHA-256

    uint8_t buf[512];
    while (f.available()) {
        size_t n = f.read(buf, sizeof(buf));
        if (n > 0) {
            mbedtls_sha256_update(&ctx, buf, n);
        }
    }
    f.close();

    uint8_t hash[32];
    mbedtls_sha256_finish(&ctx, hash);
    mbedtls_sha256_free(&ctx);

    char hex[65];
    for (int i = 0; i < 32; i++) {
        sprintf(hex + (i * 2), "%02x", hash[i]);
    }
    hex[64] = '\0';
    return String(hex);
}

bool StorageManager::verifyFileIntegrity(const String& path, const String& expectedSha256, size_t expectedSize) {
    if (!fileExists(path)) return false;
    if (expectedSize > 0) {
        size_t actualSize = getFileSize(path);
        if (actualSize != expectedSize) {
            Serial.printf("[Storage] Size mismatch for %s: expected %u, got %u\n",
                          path.c_str(), (unsigned)expectedSize, (unsigned)actualSize);
            return false;
        }
    }
    if (expectedSha256.length() > 0) {
        String actualHash = computeFileSHA256(path);
        if (!actualHash.equalsIgnoreCase(expectedSha256)) {
            Serial.printf("[Storage] Checksum mismatch for %s: expected %s, got %s\n",
                          path.c_str(), expectedSha256.c_str(), actualHash.c_str());
            return false;
        }
    }
    return true;
}

String StorageManager::getArticlePath(uint32_t articleId) {
    return String(DIR_ARTICLES) + "/" + String(articleId) + ".json";
}

String StorageManager::getAssetPath(uint32_t assetId) {
    return String(DIR_ASSETS) + "/" + String(assetId) + ".bin";
}

String StorageManager::getArticleTempPath(uint32_t articleId) {
    return String(DIR_ARTICLES) + "/" + String(articleId) + ".json.tmp";
}

String StorageManager::getAssetTempPath(uint32_t assetId) {
    return String(DIR_ASSETS) + "/" + String(assetId) + ".bin.tmp";
}

File StorageManager::openFile(const String& path, const char* mode) {
    if (!ensureMounted()) return File();
    return SD.open(path.c_str(), mode);
}

bool StorageManager::atomicWriteJson(const String& finalPath, const JsonDocument& doc, bool pretty) {
    if (!ensureMounted()) return false;
    String tmpPath = finalPath + ".tmp";
    File f = SD.open(tmpPath.c_str(), FILE_WRITE);
    if (!f) {
        Serial.printf("[Storage] Failed to open temp file for JSON writing: %s\n", tmpPath.c_str());
        return false;
    }
    size_t written = pretty ? serializeJsonPretty(doc, f) : serializeJson(doc, f);
    f.flush();
    f.close();

    if (written == 0) {
        Serial.printf("[Storage] serializeJson wrote 0 bytes to %s\n", tmpPath.c_str());
        SD.remove(tmpPath.c_str());
        return false;
    }
    return atomicRename(tmpPath, finalPath);
}

bool StorageManager::saveManifestDoc(const JsonDocument& doc) {
    return atomicWriteJson(PATH_MANIFEST, doc);
}

bool StorageManager::loadManifest(MagazineCatalog& outCatalog) {
    if (!ensureMounted() || !SD.exists(PATH_MANIFEST)) {
        return false;
    }
    File f = SD.open(PATH_MANIFEST, FILE_READ);
    if (!f) return false;
    bool ok = outCatalog.parseFromStream(f);
    f.close();
    return ok;
}

bool StorageManager::saveManifest(const String& manifestJson) {
    return atomicWriteString(PATH_MANIFEST, manifestJson);
}

String StorageManager::readManifest() {
    return readString(PATH_MANIFEST);
}

size_t StorageManager::cleanupTempFiles(const String& dirPath) {
    if (!ensureMounted()) return 0;
    File dir = SD.open(dirPath.c_str());
    if (!dir || !dir.isDirectory()) return 0;

    size_t removedCount = 0;
    File file = dir.openNextFile();
    while (file) {
        String fname = file.name();
        file.close();
        if (fname.endsWith(".tmp")) {
            String fullPath = dirPath + "/" + fname;
            if (SD.remove(fullPath.c_str())) {
                removedCount++;
                Serial.printf("[Storage] Removed stale temp file: %s\n", fullPath.c_str());
            }
        }
        file = dir.openNextFile();
    }
    dir.close();
    return removedCount;
}

size_t StorageManager::cleanOldFiles(const String& dirPath, const std::vector<String>& keepFilenames) {
    if (!ensureMounted()) return 0;
    File dir = SD.open(dirPath.c_str());
    if (!dir || !dir.isDirectory()) return 0;

    size_t removedCount = 0;
    File file = dir.openNextFile();
    while (file) {
        String fname = file.name();
        file.close();

        // Check if file is in the keep list
        bool keep = false;
        for (const auto& k : keepFilenames) {
            if (fname.equalsIgnoreCase(k) || fname.endsWith("/" + k)) {
                keep = true;
                break;
            }
        }

        if (!keep && !fname.endsWith(".json.tmp")) {
            String fullPath = dirPath + "/" + fname;
            if (SD.remove(fullPath.c_str())) {
                removedCount++;
                Serial.printf("[Storage] Reclaimed unreferenced file: %s\n", fullPath.c_str());
            }
        }
        file = dir.openNextFile();
    }
    dir.close();
    return removedCount;
}

std::vector<String> StorageManager::getPhotoFiles() {
    std::vector<String> list;
    if (!ensureMounted()) return list;
    File dir = SD.open(DIR_PHOTOS);
    if (!dir || !dir.isDirectory()) return list;

    File file = dir.openNextFile();
    while (file) {
        if (!file.isDirectory()) {
            String name = String(file.name());
            int idx = name.lastIndexOf('/');
            if (idx >= 0) name = name.substring(idx + 1);
            idx = name.lastIndexOf('\\');
            if (idx >= 0) name = name.substring(idx + 1);

            String lower = name;
            lower.toLowerCase();
            if (lower.endsWith(".jpg") || lower.endsWith(".jpeg") ||
                lower.endsWith(".png") || lower.endsWith(".bmp")) {
                list.push_back(name);
            }
        }
        file = dir.openNextFile();
    }
    dir.close();
    return list;
}

String StorageManager::getActivePhoto() {
    if (ensureMounted() && SD.exists(PATH_ACTIVE_PHOTO)) {
        File f = SD.open(PATH_ACTIVE_PHOTO, FILE_READ);
        if (f) {
            String name = f.readStringUntil('\n');
            f.close();
            name.trim();
            if (name.length() > 0) {
                String fullPath = String(DIR_PHOTOS) + "/" + name;
                if (SD.exists(fullPath.c_str())) {
                    return name;
                }
            }
        }
    }
    // Fallback: return the first photo in DIR_PHOTOS if available
    auto photos = getPhotoFiles();
    if (!photos.empty()) {
        return photos[0];
    }
    return "";
}

bool StorageManager::setActivePhoto(const String& filename) {
    if (!ensureMounted()) return false;
    File f = SD.open(PATH_ACTIVE_PHOTO, FILE_WRITE);
    if (!f) return false;
    f.println(filename);
    f.close();
    return true;
}


