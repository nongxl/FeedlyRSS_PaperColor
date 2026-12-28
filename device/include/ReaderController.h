#pragma once

#include <Arduino.h>
#include <vector>
#include "ArticleModel.h"
#include "ReaderLayout.h"
#include "MagazineView.h"
#include "StorageManager.h"
#include "PendingStateManager.h"
#include "SyncEngine.h"
#include "HAL.h"
#include "BookModel.h"
#include "BookManager.h"
#include "TxtReaderEngine.h"
#include "EpubReaderEngine.h"

enum ViewState {
    VIEW_NONE = 0,
    VIEW_COVER,
    VIEW_TOC,
    VIEW_READER,
    VIEW_MENU,
    VIEW_USB_MODAL,
    VIEW_BOOKSHELF,
    VIEW_BOOK_READER,
    VIEW_SETTINGS,
    VIEW_SYNCING,
    VIEW_WEB_PORTAL,
    VIEW_EPD_TEST,
    VIEW_EPD_TEST_RESULT
};

struct ReadingSession {
    uint8_t view = 0;
    uint32_t articleId = 0;
    int pageIndex = 0;
    int tocIndex = 0;
    String bookFilename = "";
    int bookChapter = 0;
    int bookPage = 0;
    uint32_t bookOffset = 0;
    int bookshelfIndex = 0;
};

struct SavedResumeState {
    uint32_t magic;      // 0x50415052 ("PAPR")
    uint8_t viewType;    // VIEW_COVER, VIEW_TOC, VIEW_READER, VIEW_BOOKSHELF, VIEW_BOOK_READER
    uint32_t articleId;
    int pageIndex;
    int tocIndex;
    char bookFilename[64];
    int bookChapter;
    int bookPage;
    uint32_t bookOffset;
    int bookshelfIndex;
};

extern SavedResumeState g_rtcResumeState;

class ReaderController {
public:
    static ReaderController& getInstance();

    bool init();
    void update();

    ViewState getCurrentView() const { return _currentView; }
    void switchView(ViewState newView);

    // Actions
    void openArticle(uint32_t articleId, int targetPage = -1);
    void nextPage();
    void prevPage();
    void toggleStarred();

    // State Accessors
    uint32_t getCurrentArticleId() const { return _currentArticle.meta.article_id; }
    int getCurrentPageIndex() const { return _currentPageIndex; }
    int getSelectedTocIndex() const { return _selectedTocIndex; }
    int getFeaturedArticleIndex() const;

    // Config access
    void setConfig(const DeviceConfig& cfg) { _config = cfg; }
    const DeviceConfig& getConfig() const { return _config; }

    // Sync trigger callback
    using SyncCallback = void (*)();
    void setSyncCallback(SyncCallback cb) { _syncCallback = cb; }

    // Seamless Reading Resume (Kindle-like: restores internal model without full cover blink)
    bool resumeArticle(uint32_t articleId, int pageIndex, bool renderScreen = false);
    bool resumeTOC(int tocIndex, bool renderScreen = false);
    bool resumeBook(const String& filename, int chapter = 0, int page = 0, uint32_t offset = 0, bool renderScreen = false);
    bool resumeBookshelf(int selectedIndex = 0, bool renderScreen = false);

    // Catalog query & preload (no screen refresh)
    void reloadCatalog();
    void commitTocDismissals();
    const MagazineCatalog& getCatalog() const { return _catalog; }
    bool hasArticles() const { return !_catalog.articles.empty(); }

    // Unified Button Event Handlers
    void onBtnUp();        // G10 (侧面上键 短按)
    void onBtnUpHeld();    // G10 (侧面上键 长按)
    void onBtnDown();      // G9  (侧面下键 短按)
    void onBtnDownHeld();  // G9  (侧面下键 长按)
    void onBtnTop();       // G1  (机身顶部键 短按)
    void onBtnTopHeld();   // G1  (机身顶部键 长按: 返回封面)
    void redrawCurrentView(bool forceFullClean = false);

    // Persistent Reading Session (Kindle-style RTC + SD-backed resume)
    void syncRtcResumeState();
    void saveReadingSession(bool flushImmediately = false);
    bool loadReadingSession(ReadingSession& outSession);
    bool loadReadingSession(uint8_t& outView, uint32_t& outArticleId, int& outPageIndex, int& outTocIndex);
    void clearReadingSession();
    bool hasPendingSaves() const;
    void flushPendingSaves();
    bool isBusy() const { return _tocBatchPending; }
    bool isMenuBlindView() const {
        return _currentView == VIEW_MENU ||
               _currentView == VIEW_SETTINGS ||
               _currentView == VIEW_EPD_TEST;
    }

    // Helpers
    String getNextArticleTitle() const;

    // Bookshelf & Book Reading Actions
    void openBook(int bookIndex);
    void closeBook();
    void saveBookProgress(bool flushImmediately = false);
    const BookItem& getCurrentBook() const { return _currentBook; }
    bool isReadingEpub() const { return _isReadingEpub; }
    int getSelectedBookIndex() const { return _selectedBookIndex; }

private:
    ReaderController() = default;
    ~ReaderController() = default;
    ReaderController(const ReaderController&) = delete;
    ReaderController& operator=(const ReaderController&) = delete;

    ViewState _currentView = VIEW_NONE;
    MagazineCatalog _catalog;
    DeviceConfig _config;

    // Menu View State
    int _selectedMenuIndex = 0;
    const int MENU_COUNT = 6;

    // Bookshelf View State
    int _selectedBookIndex = 0;
    int _bookshelfPageOffset = 0;
    const int BOOKSHELF_PAGE_SIZE = 4;
    BookItem _currentBook;
    bool _isReadingEpub = false;

    // Settings View Cursor
    int _selectedSettingIndex = 0;
    const int SETTING_COUNT = 4;
    SyncCallback _syncCallback = nullptr;

    // ED2208 SPI Register Fast-Refresh Test View State
    int _selectedEpdTestIndex = 0;
    const int EPD_TEST_COUNT = 6; // 5 presets + 1 full comparison suite
    ViewState _epdTestReturnView = VIEW_MENU;

    // TOC navigation & Debounced Batch Paging
    int _selectedTocIndex = 0;
    int _tocPageOffset = 0;
    const int TOC_PAGE_SIZE = 5;
    bool _tocBatchPending = false;
    uint32_t _tocLastKeyTime = 0;
    std::vector<uint32_t> _tocSkippedIds;

    // Reading State
    ArticleDetail _currentArticle;
    std::vector<RenderPage> _pages;
    int _currentPageIndex = 0;
    uint32_t _pageEnterTime = 0;
    bool _isCurrentArticleSaved = false;
    bool _catalogLoaded = false;
    bool _sessionDirty = false;

    void loadCatalog();
    void enterPhotoFrameMode();
    void applyPendingStatesOverlay();
    void commitReadingTime();
    void recordTocSkippedRange(int fromIdx, int toIdx);
};

