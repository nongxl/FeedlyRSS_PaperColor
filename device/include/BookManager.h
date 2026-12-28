#pragma once

#include <Arduino.h>
#include <vector>
#include "BookModel.h"
#include "StorageManager.h"

class BookManager {
public:
    static BookManager& getInstance();

    bool init();
    void scanBooks();

    const std::vector<BookItem>& getBooks() const { return _books; }
    int getBookCount() const { return (int)_books.size(); }
    const BookItem* getBook(int index) const;
    BookItem* getBookMutable(int index);
    BookItem* findBookMutable(const String& filename);

    // Save reading progress & bookmark
    void recordProgress(const String& filename, float progress, int currentPage, int totalPages, int currentChapter = 0, uint32_t fileOffset = 0, bool flushImmediately = false);

    // Load / Save metadata
    bool loadMeta();
    bool saveMeta();
    bool isDirty() const { return _dirty; }
    bool flushIfDirty();

private:
    BookManager() = default;
    ~BookManager() = default;
    BookManager(const BookManager&) = delete;
    BookManager& operator=(const BookManager&) = delete;

    std::vector<BookItem> _books;
    bool _initialized = false;
    bool _dirty = false;
};
