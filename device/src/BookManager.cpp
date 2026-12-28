#include "BookManager.h"
#include <ArduinoJson.h>
#include <algorithm>

BookManager& BookManager::getInstance() {
    static BookManager instance;
    return instance;
}

bool BookManager::init() {
    if (_initialized) return true;
    scanBooks();
    _initialized = true;
    return true;
}

const BookItem* BookManager::getBook(int index) const {
    if (index >= 0 && index < (int)_books.size()) {
        return &_books[index];
    }
    return nullptr;
}

BookItem* BookManager::getBookMutable(int index) {
    if (index >= 0 && index < (int)_books.size()) {
        return &_books[index];
    }
    return nullptr;
}

BookItem* BookManager::findBookMutable(const String& filename) {
    for (auto& b : _books) {
        if (b.filename.equalsIgnoreCase(filename)) {
            return &b;
        }
    }
    return nullptr;
}

void BookManager::scanBooks() {
    flushIfDirty();
    _books.clear();
    StorageManager& storage = StorageManager::getInstance();
    if (!storage.ensureMounted()) {
        Serial.println("[BookManager] Storage mount failed!");
        return;
    }

    // Ensure books directory exists
    storage.createDirectoryIfNotExists(StorageManager::DIR_BOOKS);

    File dir = SD.open(StorageManager::DIR_BOOKS);
    if (!dir || !dir.isDirectory()) {
        Serial.printf("[BookManager] Failed to open books directory: %s\n", StorageManager::DIR_BOOKS);
        return;
    }

    File file = dir.openNextFile();
    while (file) {
        if (!file.isDirectory()) {
            String name = String(file.name());
            // Extract filename if full path is returned
            int slashIdx = name.lastIndexOf('/');
            if (slashIdx >= 0) {
                name = name.substring(slashIdx + 1);
            }

            String lower = name;
            lower.toLowerCase();

            BookFormat fmt = BOOK_FORMAT_UNKNOWN;
            if (lower.endsWith(".epub")) {
                fmt = BOOK_FORMAT_EPUB;
            } else if (lower.endsWith(".txt")) {
                fmt = BOOK_FORMAT_TXT;
            }

            if (fmt != BOOK_FORMAT_UNKNOWN && !name.startsWith(".")) {
                BookItem item;
                item.filename = name;
                item.filepath = String(StorageManager::DIR_BOOKS) + "/" + name;
                item.format = fmt;
                item.fileSize = file.size();

                // Generate clean display title by removing extension
                int dotIdx = name.lastIndexOf('.');
                item.title = (dotIdx > 0) ? name.substring(0, dotIdx) : name;

                _books.push_back(item);
                Serial.printf("[BookManager] Found book: %s (%s, %u bytes)\n",
                              item.filename.c_str(), (fmt == BOOK_FORMAT_EPUB) ? "EPUB" : "TXT", (unsigned)item.fileSize);
            }
        }
        file = dir.openNextFile();
    }
    dir.close();

    // Merge bookmarks & reading states
    loadMeta();

    // Sort books: recently read first, then alphabetical by title
    std::sort(_books.begin(), _books.end(), [](const BookItem& a, const BookItem& b) {
        if (a.lastReadTime != b.lastReadTime) {
            return a.lastReadTime > b.lastReadTime;
        }
        return a.title < b.title;
    });

    Serial.printf("[BookManager] Scan complete. Total books: %d\n", (int)_books.size());
}

bool BookManager::loadMeta() {
    StorageManager& storage = StorageManager::getInstance();
    if (!storage.fileExists(StorageManager::PATH_BOOKS_META)) {
        return false;
    }

    String content = storage.readString(StorageManager::PATH_BOOKS_META);
    if (content.length() == 0) return false;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, content);
    if (err) {
        Serial.printf("[BookManager] Parse books_meta.json failed: %s\n", err.c_str());
        return false;
    }

    JsonArray arr = doc["books"].as<JsonArray>();
    for (JsonObject obj : arr) {
        String fname = obj["file_name"] | "";
        BookItem* item = findBookMutable(fname);
        if (item) {
            item->progress = obj["progress"] | 0.0f;
            item->currentChapter = obj["current_chapter"] | 0;
            item->currentPage = obj["current_page"] | 0;
            item->totalPages = obj["total_pages"] | 0;
            item->fileOffset = obj["file_offset"] | 0;
            item->lastReadTime = obj["last_read_time"] | 0;
        }
    }
    return true;
}

bool BookManager::saveMeta() {
    JsonDocument doc;
    doc["version"] = 1;
    JsonArray arr = doc["books"].to<JsonArray>();

    for (const auto& item : _books) {
        JsonObject obj = arr.add<JsonObject>();
        obj["file_name"] = item.filename;
        obj["title"] = item.title;
        obj["format"] = (item.format == BOOK_FORMAT_EPUB) ? "epub" : "txt";
        obj["file_size"] = item.fileSize;
        obj["progress"] = item.progress;
        obj["current_chapter"] = item.currentChapter;
        obj["current_page"] = item.currentPage;
        obj["total_pages"] = item.totalPages;
        obj["file_offset"] = item.fileOffset;
        obj["last_read_time"] = item.lastReadTime;
    }

    String jsonStr;
    serializeJson(doc, jsonStr);
    bool ok = StorageManager::getInstance().atomicWriteString(StorageManager::PATH_BOOKS_META, jsonStr);
    if (ok) _dirty = false;
    return ok;
}

bool BookManager::flushIfDirty() {
    if (!_dirty) return true;
    return saveMeta();
}

void BookManager::recordProgress(const String& filename, float progress, int currentPage, int totalPages, int currentChapter, uint32_t fileOffset, bool flushImmediately) {
    BookItem* item = findBookMutable(filename);
    if (!item) return;

    if (progress > 1.0f) progress = 1.0f;
    if (progress < 0.0f) progress = 0.0f;

    item->progress = progress;
    item->currentPage = currentPage;
    if (totalPages > 0) item->totalPages = totalPages;
    item->currentChapter = currentChapter;
    item->fileOffset = fileOffset;
    uint32_t nowTime = (uint32_t)time(nullptr);
    if (nowTime > item->lastReadTime) {
        item->lastReadTime = nowTime;
    } else {
        item->lastReadTime++; // Monotonically increasing fallback to preserve recency sort
    }

    _dirty = true;
    if (flushImmediately) {
        saveMeta();
    }
}
