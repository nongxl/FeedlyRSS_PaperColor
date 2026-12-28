#include "TxtReaderEngine.h"
#include "StorageManager.h"
#include <FS.h>
#include <SD.h>

TxtReaderEngine& TxtReaderEngine::getInstance() {
    static TxtReaderEngine instance;
    return instance;
}

bool TxtReaderEngine::openBook(const BookItem& book, uint32_t resumeOffset) {
    closeBook();
    _book = book;

    if (!StorageManager::getInstance().fileExists(_book.filepath)) {
        Serial.printf("[TxtReader] Failed to open file: %s\n", _book.filepath.c_str());
        return false;
    }

    _isOpen = true;
    _pageOffsets.clear();

    if (resumeOffset >= _book.fileSize) {
        resumeOffset = 0;
    }

    _currentOffset = resumeOffset;
    _pageOffsets.push_back(_currentOffset);

    uint32_t nextOffset = 0;
    bool ok = layoutPageFromOffset(_currentOffset, nextOffset);
    if (!ok) {
        Serial.println("[TxtReader] Failed to layout initial page.");
        closeBook();
        return false;
    }

    return true;
}

void TxtReaderEngine::closeBook() {
    _isOpen = false;
    _pageOffsets.clear();
    _currentPage.elements.clear();
    _currentOffset = 0;
    _hasNext = false;
}

float TxtReaderEngine::getProgress() const {
    if (_book.fileSize == 0) return 0.0f;
    float p = (float)_currentOffset / (float)_book.fileSize;
    if (p > 1.0f) p = 1.0f;
    return p;
}

bool TxtReaderEngine::nextPage() {
    if (!_isOpen || !_hasNext) return false;

    uint32_t nextOffset = 0;
    // Test layout next page
    if (!layoutPageFromOffset(_currentOffset, nextOffset)) {
        return false;
    }

    // Now advance
    _currentOffset = nextOffset;
    _pageOffsets.push_back(_currentOffset);

    uint32_t dummy = 0;
    return layoutPageFromOffset(_currentOffset, dummy);
}

bool TxtReaderEngine::prevPage() {
    if (!_isOpen || _pageOffsets.size() <= 1) return false;

    // Pop current page offset
    _pageOffsets.pop_back();
    _currentOffset = _pageOffsets.back();

    uint32_t dummy = 0;
    return layoutPageFromOffset(_currentOffset, dummy);
}

bool TxtReaderEngine::layoutPageFromOffset(uint32_t offset, uint32_t& outNextOffset) {
    if (offset >= _book.fileSize) {
        _hasNext = false;
        outNextOffset = offset;
        return false;
    }

    File file = StorageManager::getInstance().openFile(_book.filepath, FILE_READ);
    if (!file) {
        _hasNext = false;
        outNextOffset = offset;
        return false;
    }

    file.seek(offset);

    // Read chunk from SD card
    uint8_t buffer[CHUNK_SIZE + 1];
    size_t bytesRead = file.read(buffer, CHUNK_SIZE);
    file.close();
    if (bytesRead == 0) {
        _hasNext = false;
        outNextOffset = offset;
        return false;
    }
    buffer[bytesRead] = '\0';

    // Clear current elements
    _currentPage.elements.clear();
    _currentPage.page_index = (int)_pageOffsets.size() - 1;

    int currentY = ReaderLayout::MARGIN_TOP;
    const int maxY = ReaderLayout::MARGIN_TOP + ReaderLayout::CONTENT_HEIGHT;
    const int lineH = 24; // comfortable line height for efontCN_14
    const int paraGap = 8;

    size_t pos = 0;
    bool pageFull = false;

    while (pos < bytesRead && !pageFull) {
        // Find line / paragraph break in buffer
        size_t lineStart = pos;
        while (pos < bytesRead && buffer[pos] != '\n' && buffer[pos] != '\r') {
            pos++;
        }

        // Extract string safely
        size_t lineLen = pos - lineStart;
        String lineText = "";
        if (lineLen > 0) {
            char tmp[lineLen + 1];
            memcpy(tmp, &buffer[lineStart], lineLen);
            tmp[lineLen] = '\0';
            lineText = String(tmp);
        }

        // Skip \r\n
        if (pos < bytesRead && buffer[pos] == '\r') pos++;
        if (pos < bytesRead && buffer[pos] == '\n') pos++;

        lineText.trim();
        if (lineText.length() == 0) {
            // Empty line: slight vertical spacing if not top
            if (currentY > ReaderLayout::MARGIN_TOP && currentY + paraGap < maxY) {
                currentY += paraGap;
            }
            continue;
        }

        // Measure & wrap lineText into screen lines
        std::vector<String> wrappedLines;
        ReaderLayout::measureTextLines(lineText, 1, ReaderLayout::CONTENT_WIDTH, wrappedLines);

        for (size_t wi = 0; wi < wrappedLines.size(); wi++) {
            if (currentY + lineH > maxY) {
                // Page is full! Roll back pos to where this line started
                pageFull = true;
                // If it's a wrapped line inside the paragraph, we break at character boundary
                // But for simplicity in chunked stream, we set next offset to start of this paragraph or boundary
                pos = lineStart;
                break;
            }

            RenderElement el;
            el.type = BLOCK_PARAGRAPH;
            el.x = ReaderLayout::MARGIN_X;
            el.y = currentY;
            el.w = ReaderLayout::CONTENT_WIDTH;
            el.h = lineH;
            el.text = wrappedLines[wi];
            _currentPage.elements.push_back(el);

            currentY += lineH;
        }

        if (!pageFull) {
            currentY += paraGap; // Paragraph bottom margin
        }
    }

    if (pos == 0 && pageFull) {
        // Failsafe: even 1 line couldn't fit
        pos = bytesRead;
    }

    outNextOffset = offset + (uint32_t)pos;
    _hasNext = (outNextOffset < _book.fileSize);

    return true;
}
