#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <vector>

struct PendingStateItem {
    uint32_t article_id = 0;
    String state = "NEW";       // "NEW", "IN_PROGRESS", "READ", "DISMISSED"
    float progress = 0.0f;       // 0.0 ~ 1.0
    int last_page = 0;           // 0-indexed last read page
    uint32_t reading_duration_seconds = 0;
    bool is_saved = false;
    String last_read_at = "";
    uint32_t last_read_seq = 0; // Monotonic sequence for reliable ordering
};

class PendingStateManager {
public:
    static PendingStateManager& getInstance();

    bool init();
    bool saveToDisk();
    bool loadFromDisk();
    bool isDirty() const { return _dirty; }
    bool flushIfDirty();

    // State recording
    void recordProgress(uint32_t articleId, float progress, int page, uint32_t readingSeconds, bool isSaved, bool flushImmediately = false);
    void markAsRead(uint32_t articleId, uint32_t readingSeconds, bool isSaved);
    void setSaved(uint32_t articleId, bool isSaved);
    void dismissArticle(uint32_t articleId);

    // Queries
    bool hasPendingStates() const { return !_items.empty(); }
    size_t getPendingCount() const { return _items.size(); }
    const std::vector<PendingStateItem>& getItems() const { return _items; }
    const PendingStateItem* findItemConst(uint32_t articleId) const;

    // Serialization for API Batch sync
    String toBatchSyncJson(const String& sessionToken) const;
    void clearAll();

private:
    PendingStateManager() = default;
    ~PendingStateManager() = default;
    PendingStateManager(const PendingStateManager&) = delete;
    PendingStateManager& operator=(const PendingStateManager&) = delete;

    std::vector<PendingStateItem> _items;
    bool _dirty = false;
    PendingStateItem* findItem(uint32_t articleId);
};

