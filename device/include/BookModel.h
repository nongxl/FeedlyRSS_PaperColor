#pragma once

#include <Arduino.h>

enum BookFormat {
    BOOK_FORMAT_UNKNOWN = 0,
    BOOK_FORMAT_TXT,
    BOOK_FORMAT_EPUB
};

struct BookItem {
    String filename;         // e.g., "three_body.epub"
    String filepath;         // e.g., "/paperfeed/books/three_body.epub"
    String title;            // Display title (extracted from filename or meta)
    BookFormat format = BOOK_FORMAT_UNKNOWN;
    size_t fileSize = 0;     // File size in bytes

    // Reading state & bookmark
    float progress = 0.0f;   // 0.0 ~ 1.0 (e.g. 0.42 for 42%)
    int currentChapter = 0;  // Chapter index (for epub) or section
    int currentPage = 0;     // Current page index
    int totalPages = 0;      // Total estimated pages
    uint32_t fileOffset = 0; // Byte offset in file (for fast resume in TXT)
    uint32_t lastReadTime = 0; // Timestamp of last read activity
};
