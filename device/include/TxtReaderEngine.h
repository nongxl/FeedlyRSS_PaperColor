#pragma once

#include <Arduino.h>
#include <FS.h>
#include <vector>
#include "BookModel.h"
#include "ReaderLayout.h"

class TxtReaderEngine {
public:
    static TxtReaderEngine& getInstance();

    bool openBook(const BookItem& book, uint32_t resumeOffset = 0);
    void closeBook();

    bool nextPage();
    bool prevPage();

    const RenderPage& getCurrentPage() const { return _currentPage; }
    uint32_t getCurrentOffset() const { return _currentOffset; }
    int getCurrentPageNumber() const { return (int)_pageOffsets.size(); }
    float getProgress() const;
    bool hasNextPage() const { return _hasNext; }
    bool hasPrevPage() const { return _pageOffsets.size() > 1; }

    const BookItem& getBook() const { return _book; }

private:
    TxtReaderEngine() = default;
    ~TxtReaderEngine() = default;
    TxtReaderEngine(const TxtReaderEngine&) = delete;
    TxtReaderEngine& operator=(const TxtReaderEngine&) = delete;

    bool layoutPageFromOffset(uint32_t offset, uint32_t& outNextOffset);

    BookItem _book;
    bool _isOpen = false;

    uint32_t _currentOffset = 0;
    std::vector<uint32_t> _pageOffsets; // History stack for accurate prev-page navigation
    RenderPage _currentPage;
    bool _hasNext = false;

    // Buffer for chunked reading
    static const size_t CHUNK_SIZE = 3072; // 3KB buffer is plenty for 1 page of text
};
