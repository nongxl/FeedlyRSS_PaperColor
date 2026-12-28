#pragma once

#include <Arduino.h>
#include <M5GFX.h>
#include "ArticleModel.h"
#include "BookModel.h"
#include "ReaderLayout.h"
#include "Config.h"

class MagazineView {
public:
    static MagazineView& getInstance();

    // Render Cover Page (featuredIndex selects which article is showcased as lead story)
    void renderCover(const MagazineCatalog& catalog, int featuredIndex = 0);

    // Render Table of Contents
    void renderTOC(const MagazineCatalog& catalog, int selectedIndex, int pageOffset, int itemsPerPage = 4);

    // Render Reading Page
    void renderPage(const ArticleDetail& article, const RenderPage& page, int currentPage, int totalPages, bool isSaved, const String& nextArticleTitle = "");

    // Render Main Menu (Opened by long pressing TOP)
    void renderMainMenu(int selectedIndex);

    // Render Photo Frame (Permanent wallpaper before power off)
    void renderPhotoFrame(const String& photoFilename);

    // Render USB Modal Placeholder
    void renderUsbModal();

    // Render Bookshelf
    void renderBookshelf(const std::vector<BookItem>& books, int selectedIndex, int pageOffset, int itemsPerPage = 4);

    // Render Book Reading Page
    void renderBookPage(const BookItem& book, const RenderPage& page, float progress, int curPage, const String& chapterTitle = "");

    // Render Settings Page
    void renderSettings(int selectedIndex, const DeviceConfig& config);

    // Render ED2208 Fast Refresh Register Test Menu (0xE0/0xE5 + 0x30 SPI Injection)
    void renderEpdTestMenu(int selectedIndex);

    // Render Web Portal (AP Mode & QR Code)
    void renderWebPortal(const String& ssid, const String& ip);

    // Render Full Refresh Flash
    void refreshScreen(bool full = false);

private:
    MagazineView() = default;
    ~MagazineView() = default;
    MagazineView(const MagazineView&) = delete;
    MagazineView& operator=(const MagazineView&) = delete;

    void drawHeader(const String& leftText, const String& centerText = "", const String& rightText = "", bool inverted = false);
    void drawFooter(int current, int total, bool isSaved, bool inverted = false);
    void drawAssetImage(uint32_t assetId, int x, int y, int w, int h, const String& caption);
    void drawBookImage(const String& epubPath, const String& imageZipPath, int x, int y, int w, int h);
};

