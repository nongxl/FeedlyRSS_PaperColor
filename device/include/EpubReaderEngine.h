#pragma once

#include <Arduino.h>
#include <vector>
#include "BookModel.h"
#include "ReaderLayout.h"

struct EpubChapter {
    String id;
    String href;
    String title;
};

class EpubReaderEngine {
public:
    static EpubReaderEngine& getInstance();

    bool openBook(const BookItem& book, int resumeChapter = 0, int resumePage = 0);
    void closeBook();

    bool nextPage();
    bool prevPage();

    const RenderPage& getCurrentPage() const;
    int getCurrentChapterIndex() const { return _currentChapterIndex; }
    int getCurrentPageIndex() const { return _currentPageIndex; }
    int getTotalChapters() const { return (int)_chapters.size(); }
    int getTotalPagesInChapter() const { return (int)_chapterPages.size(); }
    float getProgress() const;

    bool hasNext() const;
    bool hasPrev() const;

    const BookItem& getBook() const { return _book; }
    String getCurrentChapterTitle() const;

private:
    EpubReaderEngine() = default;
    ~EpubReaderEngine() = default;
    EpubReaderEngine(const EpubReaderEngine&) = delete;
    EpubReaderEngine& operator=(const EpubReaderEngine&) = delete;

    bool parseOpfAndChapters();
    bool loadChapter(int chapterIndex);
    String cleanHtmlText(const char* html, size_t len);

    BookItem _book;
    bool _isOpen = false;

    String _opfPath = "";
    String _opfDir = "";
    std::vector<EpubChapter> _chapters;

    int _currentChapterIndex = 0;
    int _currentPageIndex = 0;
    std::vector<RenderPage> _chapterPages;
    RenderPage _emptyPage;
};
