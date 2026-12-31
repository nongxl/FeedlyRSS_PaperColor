#include "ReaderController.h"
#include "WebPortal.h"
#include "EpdFastRefreshTest.h"
#include "EpdPhase2Probe.h"

ReaderController& ReaderController::getInstance() {
    static ReaderController instance;
    return instance;
}

bool ReaderController::init() {
    if (!_catalogLoaded) {
        loadCatalog();
    }
    switchView(VIEW_COVER);
    return true;
}

void ReaderController::reloadCatalog() {
    _catalogLoaded = false;
    _currentArticle = ArticleDetail();
    _pages.clear();
    loadCatalog();
}

void ReaderController::applyPendingStatesOverlay() {
    const auto& pendingItems = PendingStateManager::getInstance().getItems();
    for (auto& art : _catalog.articles) {
        for (const auto& pi : pendingItems) {
            if (art.article_id == pi.article_id) {
                art.state = pi.state;
                art.is_saved = pi.is_saved;
                art.progress = pi.progress;
                break;
            }
        }
    }
}

void ReaderController::loadCatalog() {
    StorageManager& storage = StorageManager::getInstance();
    if (!storage.fileExists(StorageManager::PATH_MANIFEST)) {
        Serial.println("[ReaderController] Manifest file empty or missing on SD.");
        return;
    }
    size_t sz = storage.getFileSize(StorageManager::PATH_MANIFEST);
    Serial.printf("[ReaderController] Loading catalog from SD: file size=%u bytes\n", (unsigned)sz);
    if (sz > 0) {
        bool ok = storage.loadManifest(_catalog);
        _catalogLoaded = ok;
        Serial.printf("[ReaderController] Parsed catalog: ok=%d, total_articles=%d\n",
                      ok ? 1 : 0, (int)_catalog.articles.size());
    } else {
        Serial.println("[ReaderController] Manifest file is 0 bytes on SD.");
    }

    applyPendingStatesOverlay();
    _selectedTocIndex = getFeaturedArticleIndex();
}

void ReaderController::commitReadingTime() {
    if (_currentView != VIEW_READER || _pages.empty()) return;

    uint32_t now = millis();
    uint32_t elapsedSec = (now - _pageEnterTime) / 1000;
    if (elapsedSec > 300) elapsedSec = 300; // Cap single page at 5 mins to prevent idle inflation

    float progress = (float)(_currentPageIndex + 1) / (float)_pages.size();
    if (progress > 1.0f) progress = 1.0f;

    PendingStateManager::getInstance().recordProgress(
        _currentArticle.meta.article_id,
        progress,
        _currentPageIndex,
        elapsedSec,
        _isCurrentArticleSaved
    );
    _pageEnterTime = now;
}

int ReaderController::getFeaturedArticleIndex() const {
    if (_catalog.articles.empty()) return 0;

    const auto& pendingItems = PendingStateManager::getInstance().getItems();

    // 1. Check for last unfinished article (IN_PROGRESS, progress > 0.0 && progress < 0.95, state != "READ")
    // Find the one with highest last_read_seq (or latest last_read_at)
    int bestUnfinishedIdx = -1;
    uint32_t maxUnfinishedSeq = 0;
    String latestReadTime = "";

    for (size_t i = 0; i < _catalog.articles.size(); i++) {
        uint32_t id = _catalog.articles[i].article_id;
        for (const auto& pi : pendingItems) {
            if (pi.article_id == id) {
                if (pi.state != "READ" && pi.state != "DISMISSED" && pi.progress > 0.0f && pi.progress < 0.95f) {
                    if (bestUnfinishedIdx < 0 || pi.last_read_seq > maxUnfinishedSeq ||
                        (pi.last_read_seq == maxUnfinishedSeq && pi.last_read_at > latestReadTime)) {
                        bestUnfinishedIdx = (int)i;
                        maxUnfinishedSeq = pi.last_read_seq;
                        latestReadTime = pi.last_read_at;
                    }
                }
                break;
            }
        }
    }
    if (bestUnfinishedIdx >= 0) {
        return bestUnfinishedIdx;
    }

    // 2. Find the most recently read article across the issue
    int lastReadArticleIdx = -1;
    uint32_t maxReadSeq = 0;
    String latestFinishedTime = "";
    for (size_t i = 0; i < _catalog.articles.size(); i++) {
        uint32_t id = _catalog.articles[i].article_id;
        for (const auto& pi : pendingItems) {
            if (pi.article_id == id && (pi.state == "READ" || pi.progress > 0.0f)) {
                if (lastReadArticleIdx < 0 || pi.last_read_seq > maxReadSeq ||
                    (pi.last_read_seq == maxReadSeq && pi.last_read_at > latestFinishedTime)) {
                    lastReadArticleIdx = (int)i;
                    maxReadSeq = pi.last_read_seq;
                    latestFinishedTime = pi.last_read_at;
                }
                break;
            }
        }
    }

    // 3. Advance to the first UNREAD article immediately following the last read article
    if (lastReadArticleIdx >= 0) {
        for (size_t i = lastReadArticleIdx + 1; i < _catalog.articles.size(); i++) {
            bool isRead = false;
            uint32_t id = _catalog.articles[i].article_id;
            for (const auto& pi : pendingItems) {
                if (pi.article_id == id && (pi.state == "READ" || (pi.state == "DISMISSED" && !pi.is_saved))) {
                    isRead = true;
                    break;
                }
            }
            if (!isRead) {
                return (int)i;
            }
        }
    }

    // 4. Fallback: find first UNREAD article from the very beginning
    for (size_t i = 0; i < _catalog.articles.size(); i++) {
        bool isRead = false;
        uint32_t id = _catalog.articles[i].article_id;
        for (const auto& pi : pendingItems) {
            if (pi.article_id == id && pi.state == "READ") {
                isRead = true;
                break;
            }
        }
        if (!isRead) {
            return (int)i;
        }
    }

    // 5. All articles read: preserve focus on the last read article instead of jumping to 0
    return (lastReadArticleIdx >= 0) ? lastReadArticleIdx : 0;
}

void ReaderController::switchView(ViewState newView) {
    _tocBatchPending = false;
    if (_currentView == newView) {
        return; // Avoid redundant redraw of the same view
    }

    if (_currentView == VIEW_TOC && newView != VIEW_TOC) {
        commitTocDismissals();
    }
    if (_currentView == VIEW_READER && newView != VIEW_READER) {
        commitReadingTime();
    }
    if ((_currentView == VIEW_READER || _currentView == VIEW_BOOK_READER) && newView != _currentView) {
        flushPendingSaves();
    }
    if (_currentView == VIEW_WEB_PORTAL && newView != VIEW_WEB_PORTAL) {
        WebPortal::getInstance().stop();
        String cfgStr = StorageManager::getInstance().readString(StorageManager::PATH_CONFIG);
        if (cfgStr.length() > 0) {
            _config.fromJson(cfgStr);
        }
    }

    _currentView = newView;
    MagazineView& view = MagazineView::getInstance();

    switch (_currentView) {
        case VIEW_COVER:
            commitTocDismissals();
            clearReadingSession();
            flushPendingSaves();
            if (!_catalogLoaded) {
                loadCatalog();
            } else {
                applyPendingStatesOverlay();
            }
            view.renderCover(_catalog, getFeaturedArticleIndex());
            break;

        case VIEW_SETTINGS:
            view.renderSettings(_selectedSettingIndex, _config);
            break;

        case VIEW_EPD_TEST:
            view.renderEpdTestMenu(_selectedEpdTestIndex);
            break;

        case VIEW_EPD_TEST_RESULT:
            break;

        case VIEW_MENU:
            view.renderMainMenu(_selectedMenuIndex);
            break;

        case VIEW_USB_MODAL:
            view.renderUsbModal();
            break;

        case VIEW_WEB_PORTAL:
            WebPortal::getInstance().start(_config);
            view.renderWebPortal(WebPortal::getInstance().getApSSID(), WebPortal::getInstance().getApIP());
            break;

        case VIEW_BOOKSHELF:
            BookManager::getInstance().scanBooks();
            if (_selectedBookIndex >= BookManager::getInstance().getBookCount()) {
                _selectedBookIndex = std::max(0, BookManager::getInstance().getBookCount() - 1);
            }
            if (_selectedBookIndex < 0) _selectedBookIndex = 0;
            _bookshelfPageOffset = (_selectedBookIndex / BOOKSHELF_PAGE_SIZE) * BOOKSHELF_PAGE_SIZE;
            saveReadingSession(true);
            view.renderBookshelf(BookManager::getInstance().getBooks(), _selectedBookIndex, _bookshelfPageOffset, BOOKSHELF_PAGE_SIZE);
            break;

        case VIEW_BOOK_READER:
            if (_isReadingEpub) {
                const auto& page = EpubReaderEngine::getInstance().getCurrentPage();
                float prog = EpubReaderEngine::getInstance().getProgress();
                int curP = EpubReaderEngine::getInstance().getCurrentPageIndex();
                String chapTitle = EpubReaderEngine::getInstance().getCurrentChapterTitle();
                view.renderBookPage(_currentBook, page, prog, curP, chapTitle);
            } else {
                const auto& page = TxtReaderEngine::getInstance().getCurrentPage();
                float prog = TxtReaderEngine::getInstance().getProgress();
                int curP = std::max(0, TxtReaderEngine::getInstance().getCurrentPageNumber() - 1);
                view.renderBookPage(_currentBook, page, prog, curP, "");
            }
            saveBookProgress(true);
            saveReadingSession(true);
            break;

        case VIEW_TOC:
            if (!_catalogLoaded) {
                loadCatalog();
            } else {
                applyPendingStatesOverlay();
            }
            if (_selectedTocIndex >= (int)_catalog.articles.size()) {
                _selectedTocIndex = _catalog.articles.empty() ? 0 : (int)_catalog.articles.size() - 1;
            }
            if (_selectedTocIndex < 0) _selectedTocIndex = 0;
            _tocPageOffset = _selectedTocIndex;
            saveReadingSession(true);
            view.renderTOC(_catalog, _selectedTocIndex, _tocPageOffset, TOC_PAGE_SIZE);
            break;

        case VIEW_READER:
            if (!_pages.empty() && _currentPageIndex < (int)_pages.size()) {
                _pageEnterTime = millis();
                saveReadingSession(true);
                view.renderPage(_currentArticle, _pages[_currentPageIndex], _currentPageIndex, _pages.size(), _isCurrentArticleSaved, getNextArticleTitle());
            }
            break;

        case VIEW_SYNCING:
            break;
    }
}

void ReaderController::openArticle(uint32_t articleId, int targetPage) {
    // If targetPage not explicitly set, auto-resume unfinished reading progress
    if (targetPage < 0) {
        const auto* state = PendingStateManager::getInstance().findItemConst(articleId);
        if (state && state->state != "READ" && state->last_page > 0) {
            targetPage = state->last_page;
            Serial.printf("[Controller] Auto-resuming article %u at page %d\n", articleId, targetPage);
        } else {
            targetPage = 0;
        }
    }

    // Synchronize catalog selected index to current opened article
    for (size_t i = 0; i < _catalog.articles.size(); i++) {
        if (_catalog.articles[i].article_id == articleId) {
            _selectedTocIndex = (int)i;
            break;
        }
    }

    // Remove opened article from skipped list, then commit any previously skipped items
    for (auto it = _tocSkippedIds.begin(); it != _tocSkippedIds.end(); ) {
        if (*it == articleId) {
            it = _tocSkippedIds.erase(it);
        } else {
            ++it;
        }
    }
    commitTocDismissals();

    uint32_t tStart = millis();
    uint32_t parseMs = 0;
    uint32_t layoutMs = 0;
    HAL::getInstance().setHighPerformanceMode(true);

    bool cacheHit = (_currentArticle.meta.article_id == articleId && !_pages.empty());
    if (!cacheHit) {
        StorageManager& storage = StorageManager::getInstance();
        String articlePath = storage.getArticlePath(articleId);

        if (!storage.fileExists(articlePath)) {
            Serial.printf("[Controller] Article %u not found on SD card.\n", articleId);
            HAL::getInstance().setHighPerformanceMode(false);
            HAL::getInstance().showStatusMessage("Article Error", "Article file missing", "Please re-sync magazine.");
            return;
        }

        uint32_t tParse = millis();
        File f = storage.openFile(articlePath, FILE_READ);
        if (!f || !_currentArticle.parseFromFile(f)) {
            if (f) f.close();
            Serial.printf("[Controller] Failed to parse article JSON for %u\n", articleId);
            HAL::getInstance().setHighPerformanceMode(false);
            return;
        }
        f.close();
        parseMs = millis() - tParse;

        // Pre-calculate pagination using manifest asset dimension cache (zero SD header I/O)
        uint32_t tLayout = millis();
        _pages = ReaderLayout::paginate(_currentArticle, &_catalog.asset_dims);
        layoutMs = millis() - tLayout;
        if (_pages.empty()) {
            Serial.printf("[Controller] Article %u produced 0 pages.\n", articleId);
            HAL::getInstance().setHighPerformanceMode(false);
            return;
        }
    }

    // Check if saved in pending state
    _isCurrentArticleSaved = false;
    for (const auto& pi : PendingStateManager::getInstance().getItems()) {
        if (pi.article_id == articleId && pi.is_saved) {
            _isCurrentArticleSaved = true;
            break;
        }
    }

    Serial.printf("[Controller] Article %u ready in %lu ms (cache=%d, parse=%lu ms, layout=%lu ms, pages=%u)\n",
                  articleId, (unsigned long)(millis() - tStart), cacheHit ? 1 : 0,
                  (unsigned long)parseMs, (unsigned long)layoutMs, (unsigned)_pages.size());

    if (targetPage < 0) targetPage = 0;
    if (targetPage >= (int)_pages.size()) targetPage = (int)_pages.size() - 1;
    _currentPageIndex = targetPage;
    _pageEnterTime = millis();

    if (_currentView == VIEW_READER) {
        // Already in reader view (e.g., jumping directly to next/prev article):
        // bypass switchView's same-view guard and render the new article immediately!
        _tocBatchPending = false;
        saveReadingSession(true);
        MagazineView::getInstance().renderPage(
            _currentArticle,
            _pages[_currentPageIndex],
            _currentPageIndex,
            _pages.size(),
            _isCurrentArticleSaved,
            getNextArticleTitle()
        );
    } else {
        switchView(VIEW_READER);
    }
}

void ReaderController::openBook(int bookIndex) {
    const BookItem* book = BookManager::getInstance().getBook(bookIndex);
    if (!book) {
        Serial.printf("[Controller] Book at index %d not found.\n", bookIndex);
        return;
    }
    _currentBook = *book;
    _selectedBookIndex = bookIndex;
    Serial.printf("[Controller] Opening book '%s' (format: %s, chap=%d, page=%d, offset=%u)...\n",
                  _currentBook.title.c_str(), (_currentBook.format == BOOK_FORMAT_EPUB) ? "EPUB" : "TXT",
                  _currentBook.currentChapter, _currentBook.currentPage, _currentBook.fileOffset);

    bool ok = false;
    if (_currentBook.format == BOOK_FORMAT_EPUB) {
        _isReadingEpub = true;
        ok = EpubReaderEngine::getInstance().openBook(_currentBook, _currentBook.currentChapter, _currentBook.currentPage);
    } else {
        _isReadingEpub = false;
        ok = TxtReaderEngine::getInstance().openBook(_currentBook, _currentBook.fileOffset);
    }

    if (ok) {
        switchView(VIEW_BOOK_READER);
    } else {
        Serial.println("[Controller] Failed to open book!");
        HAL::getInstance().flashBoundaryWarning();
    }
}

void ReaderController::closeBook() {
    flushPendingSaves();
    if (_isReadingEpub) {
        EpubReaderEngine::getInstance().closeBook();
    } else {
        TxtReaderEngine::getInstance().closeBook();
    }
}

void ReaderController::saveBookProgress(bool flushImmediately) {
    if (_currentView != VIEW_BOOK_READER) return;

    if (_isReadingEpub) {
        float prog = EpubReaderEngine::getInstance().getProgress();
        int curChap = EpubReaderEngine::getInstance().getCurrentChapterIndex();
        int curPage = EpubReaderEngine::getInstance().getCurrentPageIndex();
        int totPages = EpubReaderEngine::getInstance().getTotalPagesInChapter();
        BookManager::getInstance().recordProgress(_currentBook.filename, prog, curPage, totPages, curChap, 0, flushImmediately);
        _currentBook.progress = prog;
        _currentBook.currentChapter = curChap;
        _currentBook.currentPage = curPage;
        _currentBook.totalPages = totPages;
        Serial.printf("[Controller] Recorded EPUB progress for '%s': chap=%d, page=%d, prog=%.1f%% (flush=%d)\n",
                      _currentBook.filename.c_str(), curChap, curPage, prog * 100.0f, flushImmediately ? 1 : 0);
    } else {
        float prog = TxtReaderEngine::getInstance().getProgress();
        int curPage = std::max(0, TxtReaderEngine::getInstance().getCurrentPageNumber() - 1);
        uint32_t offset = TxtReaderEngine::getInstance().getCurrentOffset();
        BookManager::getInstance().recordProgress(_currentBook.filename, prog, curPage, 0, 0, offset, flushImmediately);
        _currentBook.progress = prog;
        _currentBook.currentPage = curPage;
        _currentBook.fileOffset = offset;
        Serial.printf("[Controller] Recorded TXT progress for '%s': offset=%u, prog=%.1f%% (flush=%d)\n",
                      _currentBook.filename.c_str(), offset, prog * 100.0f, flushImmediately ? 1 : 0);
    }
}

bool ReaderController::resumeBook(const String& filename, int chapter, int page, uint32_t offset, bool renderScreen) {
    if (filename.length() == 0) return false;

    if (BookManager::getInstance().getBookCount() == 0) {
        BookManager::getInstance().scanBooks();
    }
    BookItem* item = BookManager::getInstance().findBookMutable(filename);
    if (!item) {
        BookManager::getInstance().scanBooks();
        item = BookManager::getInstance().findBookMutable(filename);
    }
    if (!item) {
        Serial.printf("[Controller] Resume book failed: '%s' not found on SD.\n", filename.c_str());
        return false;
    }

    _currentBook = *item;
    if (chapter >= 0) _currentBook.currentChapter = chapter;
    if (page >= 0) _currentBook.currentPage = page;
    if (offset > 0) _currentBook.fileOffset = offset;

    // Synchronize bookshelf cursor index
    for (int i = 0; i < BookManager::getInstance().getBookCount(); i++) {
        const BookItem* b = BookManager::getInstance().getBook(i);
        if (b && b->filename.equalsIgnoreCase(filename)) {
            _selectedBookIndex = i;
            break;
        }
    }

    bool ok = false;
    if (_currentBook.format == BOOK_FORMAT_EPUB) {
        _isReadingEpub = true;
        ok = EpubReaderEngine::getInstance().openBook(_currentBook, _currentBook.currentChapter, _currentBook.currentPage);
    } else {
        _isReadingEpub = false;
        ok = TxtReaderEngine::getInstance().openBook(_currentBook, _currentBook.fileOffset);
    }

    if (!ok) {
        Serial.printf("[Controller] Resume failed to parse/open book '%s'\n", filename.c_str());
        return false;
    }

    _currentView = VIEW_BOOK_READER;

    if (renderScreen) {
        redrawCurrentView(false);
    } else {
        Serial.printf("[Controller] Silently resumed book '%s' (chap=%d, page=%d, E-Paper kept)\n",
                      filename.c_str(), _currentBook.currentChapter, _currentBook.currentPage);
    }

    syncRtcResumeState();
    return true;
}

bool ReaderController::resumeBookshelf(int selectedIndex, bool renderScreen) {
    if (BookManager::getInstance().getBookCount() == 0) {
        BookManager::getInstance().scanBooks();
    }
    int count = BookManager::getInstance().getBookCount();
    if (count == 0) return false;

    if (selectedIndex < 0) selectedIndex = 0;
    if (selectedIndex >= count) selectedIndex = count - 1;

    _selectedBookIndex = selectedIndex;
    _bookshelfPageOffset = (_selectedBookIndex / BOOKSHELF_PAGE_SIZE) * BOOKSHELF_PAGE_SIZE;
    _currentView = VIEW_BOOKSHELF;

    if (renderScreen) {
        MagazineView::getInstance().renderBookshelf(
            BookManager::getInstance().getBooks(),
            _selectedBookIndex,
            _bookshelfPageOffset,
            BOOKSHELF_PAGE_SIZE
        );
    } else {
        Serial.printf("[Controller] Silently resumed bookshelf at index %d\n", _selectedBookIndex);
    }

    syncRtcResumeState();
    return true;
}

bool ReaderController::resumeArticle(uint32_t articleId, int pageIndex, bool renderScreen) {
    uint32_t tStart = millis();
    uint32_t parseMs = 0;
    uint32_t layoutMs = 0;
    HAL::getInstance().setHighPerformanceMode(true);

    bool cacheHit = (_currentArticle.meta.article_id == articleId && !_pages.empty());
    if (!cacheHit) {
        StorageManager& storage = StorageManager::getInstance();
        String articlePath = storage.getArticlePath(articleId);

        if (!storage.fileExists(articlePath)) {
            Serial.printf("[Controller] Resume failed: Article %u not found on SD card.\n", articleId);
            HAL::getInstance().setHighPerformanceMode(false);
            return false;
        }

        uint32_t tParse = millis();
        File f = storage.openFile(articlePath, FILE_READ);
        if (!f || !_currentArticle.parseFromFile(f)) {
            if (f) f.close();
            Serial.printf("[Controller] Resume failed: Failed to parse article JSON for %u\n", articleId);
            HAL::getInstance().setHighPerformanceMode(false);
            return false;
        }
        f.close();
        parseMs = millis() - tParse;

        uint32_t tLayout = millis();
        _pages = ReaderLayout::paginate(_currentArticle, &_catalog.asset_dims);
        layoutMs = millis() - tLayout;
        if (_pages.empty()) {
            HAL::getInstance().setHighPerformanceMode(false);
            return false;
        }
    }

    _isCurrentArticleSaved = false;
    for (const auto& pi : PendingStateManager::getInstance().getItems()) {
        if (pi.article_id == articleId && pi.is_saved) {
            _isCurrentArticleSaved = true;
            break;
        }
    }

    Serial.printf("[Controller] Article %u resumed in %lu ms (cache=%d, parse=%lu ms, layout=%lu ms, pages=%u)\n",
                  articleId, (unsigned long)(millis() - tStart), cacheHit ? 1 : 0,
                  (unsigned long)parseMs, (unsigned long)layoutMs, (unsigned)_pages.size());

    if (pageIndex < 0) pageIndex = 0;
    if (pageIndex >= (int)_pages.size()) pageIndex = (int)_pages.size() - 1;

    _currentPageIndex = pageIndex;
    _pageEnterTime = millis();
    _currentView = VIEW_READER;

    if (renderScreen) {
        MagazineView::getInstance().renderPage(
            _currentArticle,
            _pages[_currentPageIndex],
            _currentPageIndex,
            _pages.size(),
            _isCurrentArticleSaved,
            getNextArticleTitle()
        );
    } else {
        HAL::getInstance().setHighPerformanceMode(false);
        Serial.printf("[Controller] Silently resumed article %u at page %d (E-Paper display retained)\n", articleId, pageIndex);
    }
    syncRtcResumeState();
    return true;
}

bool ReaderController::resumeTOC(int tocIndex, bool renderScreen) {
    if (_catalog.articles.empty()) return false;
    if (tocIndex < 0) tocIndex = 0;
    if (tocIndex >= (int)_catalog.articles.size()) tocIndex = (int)_catalog.articles.size() - 1;

    _selectedTocIndex = tocIndex;
    _tocPageOffset = tocIndex;
    _currentView = VIEW_TOC;

    if (renderScreen) {
        MagazineView::getInstance().renderTOC(_catalog, _selectedTocIndex, _tocPageOffset, TOC_PAGE_SIZE);
    } else {
        Serial.printf("[Controller] Silently resumed TOC at item %d (E-Paper display retained)\n", tocIndex);
    }
    syncRtcResumeState();
    return true;
}

void ReaderController::syncRtcResumeState() {
    if (_currentView == VIEW_COVER || _currentView == VIEW_NONE) {
        memset(&g_rtcResumeState, 0, sizeof(g_rtcResumeState));
        return;
    }
    memset(&g_rtcResumeState, 0, sizeof(g_rtcResumeState));
    g_rtcResumeState.magic = 0x50415052;
    g_rtcResumeState.viewType = (uint8_t)_currentView;
    g_rtcResumeState.articleId = (_currentView == VIEW_READER) ? _currentArticle.meta.article_id : 0;
    g_rtcResumeState.pageIndex = (_currentView == VIEW_READER) ? _currentPageIndex : 0;
    g_rtcResumeState.tocIndex = _selectedTocIndex;
    if (_currentView == VIEW_BOOK_READER) {
        strncpy(g_rtcResumeState.bookFilename, _currentBook.filename.c_str(), sizeof(g_rtcResumeState.bookFilename) - 1);
        g_rtcResumeState.bookFilename[sizeof(g_rtcResumeState.bookFilename) - 1] = '\0';
        g_rtcResumeState.bookChapter = _isReadingEpub ? EpubReaderEngine::getInstance().getCurrentChapterIndex() : 0;
        g_rtcResumeState.bookPage = _isReadingEpub ?
            EpubReaderEngine::getInstance().getCurrentPageIndex() :
            std::max(0, TxtReaderEngine::getInstance().getCurrentPageNumber() - 1);
        g_rtcResumeState.bookOffset = _isReadingEpub ? 0 : TxtReaderEngine::getInstance().getCurrentOffset();
        g_rtcResumeState.bookshelfIndex = _selectedBookIndex;
    } else if (_currentView == VIEW_BOOKSHELF) {
        g_rtcResumeState.bookshelfIndex = _selectedBookIndex;
    }
}

void ReaderController::saveReadingSession(bool flushImmediately) {
    if (_currentView == VIEW_COVER || _currentView == VIEW_NONE) {
        clearReadingSession();
        return;
    }

    // Always update ultra-fast RTC RAM state (<1us, survives Light/Deep sleep without SD power)
    syncRtcResumeState();

    if (!flushImmediately) {
        _sessionDirty = true;
        return;
    }

    JsonDocument doc;
    doc["view"] = (uint8_t)_currentView;
    doc["article_id"] = (_currentView == VIEW_READER) ? _currentArticle.meta.article_id : 0;
    doc["page"] = (_currentView == VIEW_READER) ? _currentPageIndex : 0;
    doc["toc_index"] = _selectedTocIndex;

    // Bookshelf & Book Reader fields
    if (_currentView == VIEW_BOOK_READER) {
        doc["book_filename"] = _currentBook.filename;
        if (_isReadingEpub) {
            doc["book_chapter"] = EpubReaderEngine::getInstance().getCurrentChapterIndex();
            doc["book_page"] = EpubReaderEngine::getInstance().getCurrentPageIndex();
            doc["book_offset"] = 0;
        } else {
            doc["book_chapter"] = 0;
            doc["book_page"] = std::max(0, TxtReaderEngine::getInstance().getCurrentPageNumber() - 1);
            doc["book_offset"] = TxtReaderEngine::getInstance().getCurrentOffset();
        }
        doc["bookshelf_index"] = _selectedBookIndex;
    } else if (_currentView == VIEW_BOOKSHELF) {
        doc["bookshelf_index"] = _selectedBookIndex;
    }

    String jsonStr;
    serializeJson(doc, jsonStr);
    if (StorageManager::getInstance().atomicWriteString(StorageManager::PATH_LAST_SESSION, jsonStr)) {
        _sessionDirty = false;
    }
}

bool ReaderController::hasPendingSaves() const {
    return _sessionDirty || BookManager::getInstance().isDirty() || PendingStateManager::getInstance().isDirty();
}

void ReaderController::flushPendingSaves() {
    if (!hasPendingSaves()) return;
    Serial.println("[Controller] Flushing deferred reading progress to microSD...");
    BookManager::getInstance().flushIfDirty();
    PendingStateManager::getInstance().flushIfDirty();
    if (_sessionDirty) {
        saveReadingSession(true);
    }
}

bool ReaderController::loadReadingSession(ReadingSession& session) {
    StorageManager& storage = StorageManager::getInstance();
    if (!storage.fileExists(StorageManager::PATH_LAST_SESSION)) return false;

    String content = storage.readString(StorageManager::PATH_LAST_SESSION);
    if (content.length() == 0) return false;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, content);
    if (err) return false;

    session.view = doc["view"] | (uint8_t)VIEW_NONE;
    session.articleId = doc["article_id"] | 0;
    session.pageIndex = doc["page"] | 0;
    session.tocIndex = doc["toc_index"] | 0;
    session.bookFilename = doc["book_filename"] | "";
    session.bookChapter = doc["book_chapter"] | 0;
    session.bookPage = doc["book_page"] | 0;
    session.bookOffset = doc["book_offset"] | 0;
    session.bookshelfIndex = doc["bookshelf_index"] | 0;

    return (session.view == VIEW_READER || session.view == VIEW_TOC ||
            session.view == VIEW_BOOK_READER || session.view == VIEW_BOOKSHELF);
}

bool ReaderController::loadReadingSession(uint8_t& outView, uint32_t& outArticleId, int& outPageIndex, int& outTocIndex) {
    ReadingSession s;
    if (!loadReadingSession(s)) return false;
    outView = s.view;
    outArticleId = s.articleId;
    outPageIndex = s.pageIndex;
    outTocIndex = s.tocIndex;
    return (s.view == VIEW_READER || s.view == VIEW_TOC);
}

void ReaderController::clearReadingSession() {
    memset(&g_rtcResumeState, 0, sizeof(g_rtcResumeState));
    _sessionDirty = false;
    StorageManager::getInstance().deleteFile(StorageManager::PATH_LAST_SESSION);
}

void ReaderController::nextPage() {
    if (_currentView != VIEW_READER) return;

    commitReadingTime();

    if (_currentPageIndex + 1 < (int)_pages.size()) {
        _currentPageIndex++;
        saveReadingSession(false);
        _tocBatchPending = true;
        _tocLastKeyTime = millis();
        Serial.printf("[Controller] [Reader Blind Batch] DOWN -> Page %d/%d (waiting settle...)\n",
                      _currentPageIndex + 1, (int)_pages.size());
    } else {
        // Finished last page -> Mark article as READ and jump directly to the next article
        _tocBatchPending = false;
        PendingStateManager::getInstance().markAsRead(_currentArticle.meta.article_id, 0, _isCurrentArticleSaved);

        int total = (int)_catalog.articles.size();
        int curIdx = -1;
        for (int i = 0; i < total; i++) {
            if (_catalog.articles[i].article_id == _currentArticle.meta.article_id) {
                curIdx = i;
                break;
            }
        }

        if (curIdx >= 0 && curIdx + 1 < total) {
            _selectedTocIndex = curIdx + 1;
            Serial.printf("[Controller] End of article -> Jumping directly to next article #%d (%u)\n",
                          _selectedTocIndex + 1, _catalog.articles[_selectedTocIndex].article_id);
            openArticle(_catalog.articles[_selectedTocIndex].article_id);
        } else if (total > 1) {
            _selectedTocIndex = 0;
            Serial.printf("[Controller] End of last article -> Wrapping directly to first article #1 (%u)\n",
                          _catalog.articles[0].article_id);
            openArticle(_catalog.articles[0].article_id);
        } else {
            Serial.println("[Controller] Reached end of only article. Returning to TOC...");
            _selectedTocIndex = 0;
            switchView(VIEW_TOC);
        }
    }
}

void ReaderController::prevPage() {
    if (_currentView != VIEW_READER) return;

    commitReadingTime();

    if (_currentPageIndex > 0) {
        _currentPageIndex--;
        saveReadingSession(false);
        _tocBatchPending = true;
        _tocLastKeyTime = millis();
        Serial.printf("[Controller] [Reader Blind Batch] UP -> Page %d/%d (waiting settle...)\n",
                      _currentPageIndex + 1, (int)_pages.size());
    } else {
        // Already on the first page: prevent accidental exit to TOC, give clear amber pulse
        Serial.println("[Controller] Already on first page. Press [TOP] to exit to TOC.");
        HAL::getInstance().flashBoundaryWarning();
    }
}

void ReaderController::toggleStarred() {
    if (_currentView != VIEW_READER || _pages.empty()) return;

    _isCurrentArticleSaved = !_isCurrentArticleSaved;
    PendingStateManager::getInstance().setSaved(_currentArticle.meta.article_id, _isCurrentArticleSaved);

    for (auto& art : _catalog.articles) {
        if (art.article_id == _currentArticle.meta.article_id) {
            art.is_saved = _isCurrentArticleSaved;
            break;
        }
    }

    // Debounce redraw so user can continue flipping or toggling without forced 15s wait
    _tocBatchPending = true;
    _tocLastKeyTime = millis();
}

void ReaderController::onBtnUp() {
    if (_currentView == VIEW_EPD_TEST_RESULT) {
        _tocBatchPending = false;
        switchView(VIEW_EPD_TEST);
        return;
    }

    if (_currentView == VIEW_EPD_TEST) {
        // 盲操防抖：连按瞬时切项，停手 1s 后自动刷新显示最终光标；中途按 TOP 直接取消并执行
        if (_selectedEpdTestIndex > 0) {
            _selectedEpdTestIndex--;
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            HAL::getInstance().flashKeyFeedback();
            Serial.printf("[Controller] [EpdTest Blind Batch] UP -> Item #%d/%d (waiting settle...)\n",
                          _selectedEpdTestIndex + 1, EPD_TEST_COUNT);
        } else {
            HAL::getInstance().flashBoundaryWarning();
            Serial.println("[Controller] [EpdTest Blind Batch] Already at top (#1)");
        }
        return;
    }

    if (_currentView == VIEW_SETTINGS) {
        // 盲操防抖：连按瞬时切项，停手 1s 后自动刷新显示最终光标；中途按 TOP 直接切换/进入
        if (_selectedSettingIndex > 0) {
            _selectedSettingIndex--;
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            HAL::getInstance().flashKeyFeedback();
            Serial.printf("[Controller] [Settings Blind Batch] UP -> Setting #%d/%d (waiting settle...)\n",
                          _selectedSettingIndex + 1, SETTING_COUNT);
        } else {
            HAL::getInstance().flashBoundaryWarning();
            Serial.println("[Controller] [Settings Blind Batch] Already at top (#1)");
        }
        return;
    }

    if (_currentView == VIEW_MENU) {
        // 主菜单盲操防抖：连按瞬时切项，停手 1s 后自动刷新显示最终光标；中途按 TOP 直接进入目标页
        if (_selectedMenuIndex > 0) {
            _selectedMenuIndex--;
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            HAL::getInstance().flashKeyFeedback();
            Serial.printf("[Controller] [Menu Blind Batch] UP -> Item #%d/%d (waiting settle...)\n",
                          _selectedMenuIndex + 1, MENU_COUNT);
        } else {
            HAL::getInstance().flashBoundaryWarning();
            Serial.println("[Controller] [Menu Blind Batch] Already at top (#1)");
        }
        return;
    }

    if (_currentView == VIEW_USB_MODAL || _currentView == VIEW_WEB_PORTAL) {
        _tocBatchPending = false;
        switchView(VIEW_MENU);
        return;
    }

    if (_currentView == VIEW_BOOKSHELF) {
        if (_selectedBookIndex > 0) {
            _selectedBookIndex--;
            _bookshelfPageOffset = (_selectedBookIndex / BOOKSHELF_PAGE_SIZE) * BOOKSHELF_PAGE_SIZE;
            saveReadingSession(false);
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            Serial.printf("[Controller] [Bookshelf Blind Batch] UP -> Book #%d (waiting settle...)\n", _selectedBookIndex + 1);
        } else {
            HAL::getInstance().flashBoundaryWarning();
        }
        return;
    }

    if (_currentView == VIEW_BOOK_READER) {
        bool ok = false;
        if (_isReadingEpub) {
            ok = EpubReaderEngine::getInstance().prevPage();
        } else {
            ok = TxtReaderEngine::getInstance().prevPage();
        }
        if (ok) {
            saveBookProgress(false);
            saveReadingSession(false);
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            int curP = _isReadingEpub ?
                (EpubReaderEngine::getInstance().getCurrentPageIndex() + 1) :
                TxtReaderEngine::getInstance().getCurrentPageNumber();
            Serial.printf("[Controller] [Book Blind Batch] UP -> Page %d (waiting settle...)\n", curP);
        } else {
            HAL::getInstance().flashBoundaryWarning();
        }
        return;
    }

    if (_currentView == VIEW_TOC) {
        // Debounced Batch Paging: Blind continuous keypresses buffer the index
        // E-Paper full waveform only fires after user pauses for 600ms!
        if (_selectedTocIndex > 0) {
            _selectedTocIndex--;
            _tocPageOffset = _selectedTocIndex;
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            Serial.printf("[Controller] [TOC Blind Batch] UP -> Article #%d (waiting settle...)\n", _selectedTocIndex + 1);
        } else {
            // Already at #1: pressing UP returns to Cover Dashboard
            _tocBatchPending = false;
            switchView(VIEW_COVER);
        }
    } else if (_currentView == VIEW_READER) {
        prevPage();
    }
}

void ReaderController::onBtnUpHeld() {
    if (isMenuBlindView()) {
        // 菜单盲操辅助：长按 UP 主动刷新一次当前菜单界面以查看最新光标位置
        _tocBatchPending = false;
        Serial.printf("[Controller] Long Press UP in Menu (view=%d): refreshing cursor view...\n", (int)_currentView);
        redrawCurrentView(false);
        return;
    }
    if (_currentView == VIEW_TOC) {
        // Jump backward by 4 articles (1 full TOC screen) with debouncing
        if (_selectedTocIndex > 0) {
            _selectedTocIndex = std::max(0, _selectedTocIndex - 4);
            _tocPageOffset = _selectedTocIndex;
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            Serial.printf("[Controller] [TOC Blind Batch] Long UP -> Article #%d (waiting settle...)\n", _selectedTocIndex + 1);
        } else {
            _tocBatchPending = false;
            switchView(VIEW_COVER);
        }
    } else if (_currentView == VIEW_BOOKSHELF) {
        // Jump backward by 4 books (1 full Bookshelf page) with debouncing
        if (_selectedBookIndex > 0) {
            _selectedBookIndex = std::max(0, _selectedBookIndex - BOOKSHELF_PAGE_SIZE);
            _bookshelfPageOffset = (_selectedBookIndex / BOOKSHELF_PAGE_SIZE) * BOOKSHELF_PAGE_SIZE;
            saveReadingSession(false);
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            Serial.printf("[Controller] [Bookshelf Blind Batch] Long UP -> Book #%d (waiting settle...)\n", _selectedBookIndex + 1);
        } else {
            HAL::getInstance().flashBoundaryWarning();
        }
    } else if (_currentView == VIEW_BOOK_READER) {
        // Jump backward up to 5 pages with debouncing
        int moved = 0;
        for (int i = 0; i < 5; i++) {
            bool ok = _isReadingEpub ? EpubReaderEngine::getInstance().prevPage() : TxtReaderEngine::getInstance().prevPage();
            if (!ok) break;
            moved++;
        }
        if (moved > 0) {
            saveBookProgress(false);
            saveReadingSession(false);
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            Serial.printf("[Controller] [Book Blind Batch] Long UP (-%d pages, waiting settle...)\n", moved);
        } else {
            HAL::getInstance().flashBoundaryWarning();
        }
    } else if (_currentView == VIEW_READER) {
        // Switch to Previous Article directly
        _tocBatchPending = false;
        commitReadingTime();
        int total = (int)_catalog.articles.size();
        int curIdx = -1;
        for (int i = 0; i < total; i++) {
            if (_catalog.articles[i].article_id == _currentArticle.meta.article_id) {
                curIdx = i;
                break;
            }
        }
        if (curIdx > 0) {
            _selectedTocIndex = curIdx - 1;
            Serial.printf("[Controller] Long Press UP: Switching to prev article %u\n", _catalog.articles[_selectedTocIndex].article_id);
            openArticle(_catalog.articles[_selectedTocIndex].article_id);
        } else {
            Serial.println("[Controller] Long Press UP: Already on first article, returning to Cover.");
            switchView(VIEW_COVER);
        }
    }
}

void ReaderController::onBtnDown() {
    if (_currentView == VIEW_EPD_TEST_RESULT) {
        _tocBatchPending = false;
        switchView(VIEW_EPD_TEST);
        return;
    }

    if (_currentView == VIEW_EPD_TEST) {
        // 盲操防抖：连按瞬时切项，停手 1s 后自动刷新显示最终光标；中途按 TOP 直接取消并执行
        if (_selectedEpdTestIndex + 1 < EPD_TEST_COUNT) {
            _selectedEpdTestIndex++;
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            HAL::getInstance().flashKeyFeedback();
            Serial.printf("[Controller] [EpdTest Blind Batch] DOWN -> Item #%d/%d (waiting settle...)\n",
                          _selectedEpdTestIndex + 1, EPD_TEST_COUNT);
        } else {
            HAL::getInstance().flashBoundaryWarning();
            Serial.printf("[Controller] [EpdTest Blind Batch] Already at bottom (#%d)\n", EPD_TEST_COUNT);
        }
        return;
    }

    if (_currentView == VIEW_SETTINGS) {
        // 盲操防抖：连按瞬时切项，停手 1s 后自动刷新显示最终光标；中途按 TOP 直接切换/进入
        if (_selectedSettingIndex + 1 < SETTING_COUNT) {
            _selectedSettingIndex++;
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            HAL::getInstance().flashKeyFeedback();
            Serial.printf("[Controller] [Settings Blind Batch] DOWN -> Setting #%d/%d (waiting settle...)\n",
                          _selectedSettingIndex + 1, SETTING_COUNT);
        } else {
            HAL::getInstance().flashBoundaryWarning();
            Serial.printf("[Controller] [Settings Blind Batch] Already at bottom (#%d)\n", SETTING_COUNT);
        }
        return;
    }

    if (_currentView == VIEW_MENU) {
        // 主菜单盲操防抖：连按瞬时切项，停手 1s 后自动刷新显示最终光标；中途按 TOP 直接进入目标页
        if (_selectedMenuIndex + 1 < MENU_COUNT) {
            _selectedMenuIndex++;
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            HAL::getInstance().flashKeyFeedback();
            Serial.printf("[Controller] [Menu Blind Batch] DOWN -> Item #%d/%d (waiting settle...)\n",
                          _selectedMenuIndex + 1, MENU_COUNT);
        } else {
            HAL::getInstance().flashBoundaryWarning();
            Serial.printf("[Controller] [Menu Blind Batch] Already at bottom (#%d)\n", MENU_COUNT);
        }
        return;
    }

    if (_currentView == VIEW_USB_MODAL || _currentView == VIEW_WEB_PORTAL) {
        _tocBatchPending = false;
        switchView(VIEW_MENU);
        return;
    }

    if (_currentView == VIEW_BOOKSHELF) {
        int total = BookManager::getInstance().getBookCount();
        if (_selectedBookIndex + 1 < total) {
            _selectedBookIndex++;
            _bookshelfPageOffset = (_selectedBookIndex / BOOKSHELF_PAGE_SIZE) * BOOKSHELF_PAGE_SIZE;
            saveReadingSession(false);
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            Serial.printf("[Controller] [Bookshelf Blind Batch] DOWN -> Book #%d (waiting settle...)\n", _selectedBookIndex + 1);
        } else {
            HAL::getInstance().flashBoundaryWarning();
        }
        return;
    }

    if (_currentView == VIEW_BOOK_READER) {
        bool ok = false;
        if (_isReadingEpub) {
            ok = EpubReaderEngine::getInstance().nextPage();
        } else {
            ok = TxtReaderEngine::getInstance().nextPage();
        }
        if (ok) {
            saveBookProgress(false);
            saveReadingSession(false);
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            int curP = _isReadingEpub ?
                (EpubReaderEngine::getInstance().getCurrentPageIndex() + 1) :
                TxtReaderEngine::getInstance().getCurrentPageNumber();
            Serial.printf("[Controller] [Book Blind Batch] DOWN -> Page %d (waiting settle...)\n", curP);
        } else {
            HAL::getInstance().flashBoundaryWarning();
        }
        return;
    }

    if (_currentView == VIEW_COVER) {
        if (!_catalog.articles.empty()) {
            _selectedTocIndex = getFeaturedArticleIndex();
            switchView(VIEW_TOC);
        } else {
            Serial.println("[Controller] No articles in catalog. Please sync first.");
        }
    } else if (_currentView == VIEW_TOC) {
        // Debounced Batch Paging: Blind continuous keypresses buffer the index
        // LED flashes instantly on each click, E-Paper full refresh only fires once when settled!
        int total = (int)_catalog.articles.size();
        if (total <= 0) return;

        if (_selectedTocIndex + 1 < total) {
            int oldIdx = _selectedTocIndex;
            _selectedTocIndex++;
            _tocPageOffset = _selectedTocIndex;
            recordTocSkippedRange(oldIdx, _selectedTocIndex);
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            Serial.printf("[Controller] [TOC Blind Batch] DOWN -> Article #%d (waiting settle...)\n", _selectedTocIndex + 1);
        } else if (total > 1) {
            // Wrap around from last article back to the very first (newest) article
            _selectedTocIndex = 0;
            _tocPageOffset = 0;
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            Serial.println("[Controller] [TOC Blind Batch] DOWN at last article -> Wrapping back to Article #1 (waiting settle...)");
        } else {
            Serial.println("[Controller] Only 1 article in TOC.");
            HAL::getInstance().flashBoundaryWarning();
        }
    } else if (_currentView == VIEW_READER) {
        nextPage();
    }
}

void ReaderController::onBtnDownHeld() {
    if (isMenuBlindView()) {
        // 菜单盲操辅助：长按 DOWN 主动刷新一次当前菜单界面以查看最新光标位置
        _tocBatchPending = false;
        Serial.printf("[Controller] Long Press DOWN in Menu (view=%d): refreshing cursor view...\n", (int)_currentView);
        redrawCurrentView(false);
        return;
    }
    if (_currentView == VIEW_TOC) {
        // Jump forward by 4 articles (1 full TOC screen) with debouncing; wrap to #1 from last article
        int total = (int)_catalog.articles.size();
        if (total <= 0) return;

        if (_selectedTocIndex + 1 < total) {
            int oldIdx = _selectedTocIndex;
            _selectedTocIndex = std::min(total - 1, _selectedTocIndex + 4);
            _tocPageOffset = _selectedTocIndex;
            recordTocSkippedRange(oldIdx, _selectedTocIndex);
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            Serial.printf("[Controller] [TOC Blind Batch] Long DOWN -> Article #%d (waiting settle...)\n", _selectedTocIndex + 1);
        } else if (total > 1) {
            _selectedTocIndex = 0;
            _tocPageOffset = 0;
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            Serial.println("[Controller] [TOC Blind Batch] Long DOWN at last article -> Wrapping back to Article #1 (waiting settle...)");
        } else {
            HAL::getInstance().flashBoundaryWarning();
        }
    } else if (_currentView == VIEW_BOOKSHELF) {
        // Jump forward by 4 books (1 full Bookshelf page) with debouncing
        int total = BookManager::getInstance().getBookCount();
        if (_selectedBookIndex + 1 < total) {
            _selectedBookIndex = std::min(total - 1, _selectedBookIndex + BOOKSHELF_PAGE_SIZE);
            _bookshelfPageOffset = (_selectedBookIndex / BOOKSHELF_PAGE_SIZE) * BOOKSHELF_PAGE_SIZE;
            saveReadingSession(false);
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            Serial.printf("[Controller] [Bookshelf Blind Batch] Long DOWN -> Book #%d (waiting settle...)\n", _selectedBookIndex + 1);
        } else {
            HAL::getInstance().flashBoundaryWarning();
        }
    } else if (_currentView == VIEW_BOOK_READER) {
        // Jump forward up to 5 pages with debouncing
        int moved = 0;
        for (int i = 0; i < 5; i++) {
            bool ok = _isReadingEpub ? EpubReaderEngine::getInstance().nextPage() : TxtReaderEngine::getInstance().nextPage();
            if (!ok) break;
            moved++;
        }
        if (moved > 0) {
            saveBookProgress(false);
            saveReadingSession(false);
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
            Serial.printf("[Controller] [Book Blind Batch] Long DOWN (+%d pages, waiting settle...)\n", moved);
        } else {
            HAL::getInstance().flashBoundaryWarning();
        }
    } else if (_currentView == VIEW_READER) {
        // Switch to Next Article directly (User skips unread article by holding DOWN)
        _tocBatchPending = false;
        commitReadingTime();
        if (!_isCurrentArticleSaved && _currentArticle.meta.article_id > 0) {
            Serial.printf("[Controller] User skipped article %u by holding DOWN, marking as DISMISSED\n", _currentArticle.meta.article_id);
            PendingStateManager::getInstance().dismissArticle(_currentArticle.meta.article_id);
        }
        int total = (int)_catalog.articles.size();
        int curIdx = -1;
        for (int i = 0; i < total; i++) {
            if (_catalog.articles[i].article_id == _currentArticle.meta.article_id) {
                curIdx = i;
                break;
            }
        }
        if (curIdx >= 0 && curIdx + 1 < total) {
            _selectedTocIndex = curIdx + 1;
            Serial.printf("[Controller] Long Press DOWN: Switching to next article %u\n", _catalog.articles[_selectedTocIndex].article_id);
            openArticle(_catalog.articles[_selectedTocIndex].article_id);
        } else if (total > 1) {
            _selectedTocIndex = 0;
            Serial.printf("[Controller] Long Press DOWN at last article: Wrapping to first article %u\n", _catalog.articles[0].article_id);
            openArticle(_catalog.articles[0].article_id);
        } else {
            Serial.println("[Controller] Long Press DOWN: Only 1 article available.");
            HAL::getInstance().flashBoundaryWarning();
        }
    }
}

void ReaderController::onBtnTop() {
    if (_currentView == VIEW_MENU) {
        _tocBatchPending = false; // Cancel pending menu cursor redraw and directly open target
        if (_selectedMenuIndex == 0) {
            // 0: Bookshelf
            switchView(VIEW_BOOKSHELF);
        } else if (_selectedMenuIndex == 1) {
            // 1: Wireless Web Portal (AP Mode)
            switchView(VIEW_WEB_PORTAL);
        } else if (_selectedMenuIndex == 2) {
            // 2: Sync Now
            if (_syncCallback) {
                _syncCallback();
            } else {
                switchView(VIEW_COVER);
            }
        } else if (_selectedMenuIndex == 3) {
            // 3: Settings
            _selectedSettingIndex = 0;
            switchView(VIEW_SETTINGS);
        } else if (_selectedMenuIndex == 4) {
            // 4: Photo Frame (Display active photo and power off completely)
            enterPhotoFrameMode();
        } else if (_selectedMenuIndex == 5) {
            // 5: ED2208 SPI Register Fast-Refresh Test Lab
            _epdTestReturnView = VIEW_MENU;
            _selectedEpdTestIndex = 0;
            switchView(VIEW_EPD_TEST);
        }
        return;
    }

    if (_currentView == VIEW_EPD_TEST_RESULT) {
        _tocBatchPending = false;
        switchView(VIEW_EPD_TEST);
        return;
    }

    if (_currentView == VIEW_EPD_TEST) {
        _tocBatchPending = false;
        if (_selectedEpdTestIndex == 0) {
            EpdFastRefreshTest::getInstance().runPllSweepSuite();
        } else if (_selectedEpdTestIndex == 1) {
            EpdFastRefreshTest::getInstance().runTempProbeSuite();
        } else if (_selectedEpdTestIndex == 2) {
            EpdPhase2Probe::getInstance().runSpiAndPsrProbeSuite();
        } else if (_selectedEpdTestIndex == 3) {
            EpdPhase2Probe::getInstance().runDrfAndPartialProbeSuite();
        } else {
            EpdFastRefreshTest::getInstance().runSinglePresetTest(_selectedEpdTestIndex - 4);
        }
        _currentView = VIEW_EPD_TEST_RESULT;
        return;
    }

    if (_currentView == VIEW_USB_MODAL || _currentView == VIEW_WEB_PORTAL) {
        _tocBatchPending = false;
        switchView(VIEW_MENU);
        return;
    }

    if (_currentView == VIEW_BOOKSHELF) {
        _tocBatchPending = false; // Cancel pending bookshelf cursor redraw and directly open book
        if (BookManager::getInstance().getBookCount() > 0 && _selectedBookIndex < BookManager::getInstance().getBookCount()) {
            openBook(_selectedBookIndex);
        } else {
            HAL::getInstance().flashBoundaryWarning();
        }
        return;
    }

    if (_currentView == VIEW_BOOK_READER) {
        _tocBatchPending = false;
        saveBookProgress(true);
        String closedFilename = _currentBook.filename;
        closeBook();
        _currentView = VIEW_BOOKSHELF;
        BookManager::getInstance().scanBooks();
        for (int i = 0; i < BookManager::getInstance().getBookCount(); i++) {
            const BookItem* b = BookManager::getInstance().getBook(i);
            if (b && b->filename.equalsIgnoreCase(closedFilename)) {
                _selectedBookIndex = i;
                break;
            }
        }
        _bookshelfPageOffset = (_selectedBookIndex / BOOKSHELF_PAGE_SIZE) * BOOKSHELF_PAGE_SIZE;
        MagazineView::getInstance().renderBookshelf(
            BookManager::getInstance().getBooks(),
            _selectedBookIndex,
            _bookshelfPageOffset,
            BOOKSHELF_PAGE_SIZE
        );
        saveReadingSession(true);
        return;
    }

    if (_currentView == VIEW_COVER) {
        if (!_catalog.articles.empty()) {
            int featIdx = getFeaturedArticleIndex();
            if (featIdx < 0 || featIdx >= (int)_catalog.articles.size()) featIdx = 0;
            uint32_t artId = _catalog.articles[featIdx].article_id;
            _selectedTocIndex = featIdx;

            int targetPage = 0;
            const auto* state = PendingStateManager::getInstance().findItemConst(artId);
            if (state && state->state != "READ" && state->last_page > 0) {
                targetPage = state->last_page;
                Serial.printf("[Controller] Cover [TOP]: Resuming unfinished article %u at page %d\n", artId, targetPage);
            } else {
                Serial.printf("[Controller] Cover [TOP]: Opening article %u from start (page 0)\n", artId);
            }
            openArticle(artId, targetPage);
        }
    } else if (_currentView == VIEW_SETTINGS) {
        // Toggle selected setting value (debounced so multiple toggles/navigations only refresh once!)
        if (_selectedSettingIndex == 0) {
            // Toggle Sync Mode
            if (_config.sync_mode.equalsIgnoreCase("SERVER_SYNC")) {
                _config.sync_mode = "DIRECT_RSS";
            } else {
                _config.sync_mode = "SERVER_SYNC";
                SyncEngine::getInstance().forceFullSync();
            }
            StorageManager::getInstance().atomicWriteString(StorageManager::PATH_CONFIG, _config.toJson());
            Serial.printf("[Controller] [Settings Blind Batch] Sync mode toggled to %s (waiting settle...)\n", _config.sync_mode.c_str());
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
        } else if (_selectedSettingIndex == 1) {
            // Cycle Daily Auto-Sync Frequency: 2 -> 3 -> 4 -> 1 -> 0(off) -> 2
            uint8_t cur = (_config.auto_sync_enabled) ? _config.auto_sync_per_day : 0;
            uint8_t next = 2;
            if (cur == 2) next = 3;
            else if (cur == 3) next = 4;
            else if (cur == 4) next = 1;
            else if (cur == 1) next = 0;
            else next = 2;

            _config.auto_sync_enabled = (next > 0);
            _config.auto_sync_per_day = next;
            StorageManager::getInstance().atomicWriteString(StorageManager::PATH_CONFIG, _config.toJson());
            Serial.printf("[Controller] [Settings Blind Batch] Auto-sync cycled to %u/day (waiting settle...)\n", next);
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
        } else if (_selectedSettingIndex == 2) {
            // Cycle Display Speed Profile: PLL 100Hz (~8.3s) -> Standard 50Hz (~16s) -> Experimental Turbo Cut
            HAL::getInstance().cycleDisplaySpeedProfile();
            Serial.printf("[Controller] [Settings Blind Batch] Display profile cycled to %d (waiting settle...)\n",
                          (int)HAL::getInstance().getDisplaySpeedProfile());
            _tocBatchPending = true;
            _tocLastKeyTime = millis();
        } else if (_selectedSettingIndex == 3) {
            // Enter ED2208 SPI Register Fast-Refresh Lab
            _tocBatchPending = false;
            _epdTestReturnView = VIEW_SETTINGS;
            _selectedEpdTestIndex = 0;
            switchView(VIEW_EPD_TEST);
        }
    } else if (_currentView == VIEW_TOC) {
        _tocBatchPending = false; // Immediately cancel pending debounce and open
        int total = (int)_catalog.articles.size();
        if (_selectedTocIndex >= 0 && _selectedTocIndex < total) {
            openArticle(_catalog.articles[_selectedTocIndex].article_id);
        }
    } else if (_currentView == VIEW_READER) {
        // [TOP] Key in Reader View returns directly to TOC article list
        _tocBatchPending = false;
        Serial.println("[Controller] [TOP] Key pressed: Returning to Table of Contents.");
        commitReadingTime();
        for (size_t i = 0; i < _catalog.articles.size(); i++) {
            if (_catalog.articles[i].article_id == _currentArticle.meta.article_id) {
                _selectedTocIndex = (int)i;
                break;
            }
        }
        switchView(VIEW_TOC);
    }
}

void ReaderController::onBtnTopHeld() {
    _tocBatchPending = false;
    if (_currentView == VIEW_COVER) {
        Serial.println("[Controller] Long Press TOP on Cover -> Opening Main Menu");
        _selectedMenuIndex = 0;
        switchView(VIEW_MENU);
        return;
    } else if (_currentView == VIEW_MENU) {
        Serial.println("[Controller] Long Press TOP in Menu -> Returning to Cover");
        switchView(VIEW_COVER);
        return;
    } else if (_currentView == VIEW_EPD_TEST || _currentView == VIEW_EPD_TEST_RESULT) {
        Serial.println("[Controller] Long Press TOP in EPD Test -> Returning to previous menu");
        switchView(_epdTestReturnView);
        return;
    } else if (_currentView == VIEW_SETTINGS || _currentView == VIEW_USB_MODAL || _currentView == VIEW_WEB_PORTAL) {
        Serial.println("[Controller] Long Press TOP in Settings/Modal/Portal -> Returning to Menu");
        switchView(VIEW_MENU);
        return;
    } else if (_currentView == VIEW_BOOKSHELF) {
        Serial.println("[Controller] Long Press TOP in Bookshelf -> Returning to Menu");
        clearReadingSession();
        switchView(VIEW_MENU);
        return;
    } else if (_currentView == VIEW_BOOK_READER) {
        Serial.println("[Controller] Long Press TOP in Book Reader -> Returning to Cover");
        saveBookProgress();
        closeBook();
        clearReadingSession();
        switchView(VIEW_COVER);
        return;
    }

    Serial.println("[Controller] [TOP] Key held: Returning to Cover Dashboard.");
    if (_currentView == VIEW_READER) {
        commitReadingTime();
    }
    clearReadingSession();
    switchView(VIEW_COVER);
}

String ReaderController::getNextArticleTitle() const {
    int total = (int)_catalog.articles.size();
    for (int i = 0; i < total; i++) {
        if (_catalog.articles[i].article_id == _currentArticle.meta.article_id) {
            if (i + 1 < total) {
                return _catalog.articles[i + 1].title;
            } else if (total > 1) {
                return _catalog.articles[0].title;
            }
            break;
        }
    }
    return "";
}

void ReaderController::redrawCurrentView(bool forceFullClean) {
    if (forceFullClean) {
        HAL::getInstance().triggerDeepClean();
    }
    switch (_currentView) {
        case VIEW_COVER:
            MagazineView::getInstance().renderCover(_catalog, getFeaturedArticleIndex());
            break;
        case VIEW_SETTINGS:
            MagazineView::getInstance().renderSettings(_selectedSettingIndex, _config);
            break;
        case VIEW_EPD_TEST:
            MagazineView::getInstance().renderEpdTestMenu(_selectedEpdTestIndex);
            break;
        case VIEW_EPD_TEST_RESULT:
            break;
        case VIEW_MENU:
            MagazineView::getInstance().renderMainMenu(_selectedMenuIndex);
            break;
        case VIEW_USB_MODAL:
            MagazineView::getInstance().renderUsbModal();
            break;
        case VIEW_WEB_PORTAL:
            MagazineView::getInstance().renderWebPortal(WebPortal::getInstance().getApSSID(), WebPortal::getInstance().getApIP());
            break;
        case VIEW_BOOKSHELF:
            MagazineView::getInstance().renderBookshelf(
                BookManager::getInstance().getBooks(),
                _selectedBookIndex,
                _bookshelfPageOffset,
                BOOKSHELF_PAGE_SIZE
            );
            break;
        case VIEW_BOOK_READER:
            if (_isReadingEpub) {
                const auto& page = EpubReaderEngine::getInstance().getCurrentPage();
                float prog = EpubReaderEngine::getInstance().getProgress();
                int curP = EpubReaderEngine::getInstance().getCurrentPageIndex();
                String chapTitle = EpubReaderEngine::getInstance().getCurrentChapterTitle();
                MagazineView::getInstance().renderBookPage(_currentBook, page, prog, curP, chapTitle);
            } else {
                const auto& page = TxtReaderEngine::getInstance().getCurrentPage();
                float prog = TxtReaderEngine::getInstance().getProgress();
                int curP = std::max(0, TxtReaderEngine::getInstance().getCurrentPageNumber() - 1);
                MagazineView::getInstance().renderBookPage(_currentBook, page, prog, curP, "");
            }
            break;
        case VIEW_TOC:
            _tocPageOffset = _selectedTocIndex;
            MagazineView::getInstance().renderTOC(_catalog, _selectedTocIndex, _tocPageOffset, TOC_PAGE_SIZE);
            break;
        case VIEW_READER:
            if (!_pages.empty() && _currentPageIndex < (int)_pages.size()) {
                MagazineView::getInstance().renderPage(
                    _currentArticle,
                    _pages[_currentPageIndex],
                    _currentPageIndex,
                    _pages.size(),
                    _isCurrentArticleSaved,
                    getNextArticleTitle()
                );
            }
            break;
        default:
            break;
    }
}

void ReaderController::update() {
    // Universal Debounced Batch Paging / Blind Keypress Settlement
    // Menu/Settings/Lab views use 1000ms settle window (comfortable continuous clicks & TOP jump, then refreshes cursor)
    if (_tocBatchPending) {
        uint32_t settleMs = isMenuBlindView() ? 1000UL : 600UL;
        if (millis() - _tocLastKeyTime >= settleMs) {
            _tocBatchPending = false;
            Serial.printf("[Controller] Debounced Blind Batch settled: rendering view=%d...\n", (int)_currentView);
            redrawCurrentView(false);
            saveReadingSession(false);
        }
    }
}

void ReaderController::recordTocSkippedRange(int fromIdx, int toIdx) {
    int total = (int)_catalog.articles.size();
    for (int i = fromIdx; i < toIdx && i < total; i++) {
        if (i < 0) continue;
        uint32_t artId = _catalog.articles[i].article_id;
        const auto* st = PendingStateManager::getInstance().findItemConst(artId);
        if (st && (st->is_saved || st->state == "READ")) continue; // Don't skip saved or already-read
        bool exists = false;
        for (uint32_t id : _tocSkippedIds) {
            if (id == artId) { exists = true; break; }
        }
        if (!exists) {
            _tocSkippedIds.push_back(artId);
        }
    }
}

void ReaderController::commitTocDismissals() {
    if (_tocSkippedIds.empty()) return;
    int count = 0;
    for (uint32_t artId : _tocSkippedIds) {
        const auto* st = PendingStateManager::getInstance().findItemConst(artId);
        if (!st || (!st->is_saved && st->state != "READ")) {
            PendingStateManager::getInstance().dismissArticle(artId);
            count++;
        }
    }
    _tocSkippedIds.clear();
    if (count > 0) {
        Serial.printf("[Controller] Marked %d skipped TOC article(s) as DISMISSED for next sync.\n", count);
    }
}

void ReaderController::enterPhotoFrameMode() {
    Serial.println("[Controller] Entering Photo Frame Mode...");
    StorageManager& storage = StorageManager::getInstance();
    String activePhoto = storage.getActivePhoto();

    if (activePhoto.length() == 0) {
        Serial.println("[Controller] No active photo found on SD card.");
        MagazineView::getInstance().renderPhotoFrame("");
        // Return back to Menu view
        redrawCurrentView();
        return;
    }

    // Clear reading session so that when user next turns on device, it boots cleanly to Cover
    clearReadingSession();

    // Render photo to screen and commit with full color refresh
    MagazineView::getInstance().renderPhotoFrame(activePhoto);

    // Completely power down device!
    Serial.println("[Controller] Photo Frame displayed successfully. Shutting down power now!");
    HAL& hal = HAL::getInstance();
    hal.setLedPattern(LED_PATTERN_OFF);
    hal.setSdCardPower(false);
    hal.powerOffEpd();
    storage.suspend();

    // Power off via PMIC
    M5.Power.powerOff();
    // Fallback: in case USB power is connected and device doesn't cut power, enter 0s deep sleep
    hal.enterDeepSleep(0);
}


