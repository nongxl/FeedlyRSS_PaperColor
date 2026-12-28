#include "PendingStateManager.h"
#include "StorageManager.h"
#include "HAL.h"

static uint32_t s_readSeqCounter = 0;

PendingStateManager& PendingStateManager::getInstance() {
    static PendingStateManager instance;
    return instance;
}

bool PendingStateManager::init() {
    return loadFromDisk();
}

PendingStateItem* PendingStateManager::findItem(uint32_t articleId) {
    for (auto& item : _items) {
        if (item.article_id == articleId) {
            return &item;
        }
    }
    return nullptr;
}

const PendingStateItem* PendingStateManager::findItemConst(uint32_t articleId) const {
    for (const auto& item : _items) {
        if (item.article_id == articleId) {
            return &item;
        }
    }
    return nullptr;
}

void PendingStateManager::recordProgress(uint32_t articleId, float progress, int page, uint32_t readingSeconds, bool isSaved, bool flushImmediately) {
    String nowIso = HAL::getInstance().getRTCDateTime().toIsoString();
    PendingStateItem* item = findItem(articleId);

    if (item) {
        if (progress > item->progress) {
            item->progress = progress;
        }
        item->last_page = page;
        item->reading_duration_seconds += readingSeconds;
        if (isSaved) item->is_saved = true;
        if (item->state != "READ") {
            item->state = (item->progress >= 0.95f) ? "READ" : "IN_PROGRESS";
        }
        item->last_read_at = nowIso;
        item->last_read_seq = ++s_readSeqCounter;
    } else {
        PendingStateItem newItem;
        newItem.article_id = articleId;
        newItem.progress = progress;
        newItem.last_page = page;
        newItem.reading_duration_seconds = readingSeconds;
        newItem.is_saved = isSaved;
        newItem.state = (progress >= 0.95f) ? "READ" : "IN_PROGRESS";
        newItem.last_read_at = nowIso;
        newItem.last_read_seq = ++s_readSeqCounter;
        _items.push_back(newItem);
    }
    _dirty = true;
    if (flushImmediately) {
        saveToDisk();
    }
}

void PendingStateManager::markAsRead(uint32_t articleId, uint32_t readingSeconds, bool isSaved) {
    String nowIso = HAL::getInstance().getRTCDateTime().toIsoString();
    PendingStateItem* item = findItem(articleId);

    if (item) {
        item->state = "READ";
        item->progress = 1.0f;
        item->reading_duration_seconds += readingSeconds;
        if (isSaved) item->is_saved = true;
        item->last_read_at = nowIso;
        item->last_read_seq = ++s_readSeqCounter;
    } else {
        PendingStateItem newItem;
        newItem.article_id = articleId;
        newItem.state = "READ";
        newItem.progress = 1.0f;
        newItem.reading_duration_seconds = readingSeconds;
        newItem.is_saved = isSaved;
        newItem.last_read_at = nowIso;
        newItem.last_read_seq = ++s_readSeqCounter;
        _items.push_back(newItem);
    }
    saveToDisk();
}

void PendingStateManager::setSaved(uint32_t articleId, bool isSaved) {
    String nowIso = HAL::getInstance().getRTCDateTime().toIsoString();
    PendingStateItem* item = findItem(articleId);

    if (item) {
        item->is_saved = isSaved;
        item->last_read_at = nowIso;
    } else {
        PendingStateItem newItem;
        newItem.article_id = articleId;
        newItem.state = "IN_PROGRESS";
        newItem.progress = 0.0f;
        newItem.reading_duration_seconds = 0;
        newItem.is_saved = isSaved;
        newItem.last_read_at = nowIso;
        _items.push_back(newItem);
    }
    saveToDisk();
}

void PendingStateManager::dismissArticle(uint32_t articleId) {
    String nowIso = HAL::getInstance().getRTCDateTime().toIsoString();
    PendingStateItem* item = findItem(articleId);

    if (item) {
        item->state = "DISMISSED";
        item->last_read_at = nowIso;
    } else {
        PendingStateItem newItem;
        newItem.article_id = articleId;
        newItem.state = "DISMISSED";
        newItem.progress = 0.0f;
        newItem.reading_duration_seconds = 0;
        newItem.is_saved = false;
        newItem.last_read_at = nowIso;
        _items.push_back(newItem);
    }
    saveToDisk();
}

bool PendingStateManager::saveToDisk() {
    JsonDocument doc;
    JsonArray arr = doc["states"].to<JsonArray>();

    for (const auto& item : _items) {
        JsonObject obj = arr.add<JsonObject>();
        obj["article_id"] = item.article_id;
        obj["state"] = item.state;
        obj["progress"] = item.progress;
        obj["last_page"] = item.last_page;
        obj["reading_duration_seconds"] = item.reading_duration_seconds;
        obj["is_saved"] = item.is_saved;
        obj["last_read_at"] = item.last_read_at;
        obj["last_read_seq"] = item.last_read_seq;
    }

    String jsonStr;
    serializeJson(doc, jsonStr);
    bool ok = StorageManager::getInstance().atomicWriteString(StorageManager::PATH_PENDING_STATES, jsonStr);
    if (ok) _dirty = false;
    return ok;
}

bool PendingStateManager::flushIfDirty() {
    if (!_dirty) return true;
    return saveToDisk();
}

bool PendingStateManager::loadFromDisk() {
    _items.clear();
    String content = StorageManager::getInstance().readString(StorageManager::PATH_PENDING_STATES);
    if (content.length() == 0) return true;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, content);
    if (err) {
        Serial.printf("[PendingState] Failed to parse pending_states.json: %s\n", err.c_str());
        return false;
    }

    JsonArray arr = doc["states"].as<JsonArray>();
    for (JsonObject obj : arr) {
        PendingStateItem item;
        item.article_id = obj["article_id"] | 0;
        item.state = obj["state"] | "IN_PROGRESS";
        item.progress = obj["progress"] | 0.0f;
        item.last_page = obj["last_page"] | 0;
        item.reading_duration_seconds = obj["reading_duration_seconds"] | 0;
        item.is_saved = obj["is_saved"] | false;
        item.last_read_at = obj["last_read_at"] | "";
        item.last_read_seq = obj["last_read_seq"] | 0;
        if (item.last_read_seq > s_readSeqCounter) {
            s_readSeqCounter = item.last_read_seq;
        }
        _items.push_back(item);
    }
    Serial.printf("[PendingState] Loaded %u pending states from disk.\n", (unsigned)_items.size());
    return true;
}

String PendingStateManager::toBatchSyncJson(const String& sessionToken) const {
    JsonDocument doc;
    if (sessionToken.length() > 0) {
        doc["session_token"] = sessionToken;
    }
    JsonArray arr = doc["states"].to<JsonArray>();

    for (const auto& item : _items) {
        JsonObject obj = arr.add<JsonObject>();
        obj["article_id"] = item.article_id;
        obj["state"] = item.state;
        obj["progress"] = item.progress;
        obj["reading_duration_seconds"] = item.reading_duration_seconds;
        obj["is_saved"] = item.is_saved;
        if (item.last_read_at.length() > 0) {
            obj["last_read_at"] = item.last_read_at;
        }
    }

    String out;
    serializeJson(doc, out);
    return out;
}

void PendingStateManager::clearAll() {
    _items.clear();
    StorageManager::getInstance().deleteFile(StorageManager::PATH_PENDING_STATES);
}

