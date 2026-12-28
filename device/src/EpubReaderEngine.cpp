#include "EpubReaderEngine.h"
#include "StorageManager.h"
#include "MiniZipReader.h"
#include <FS.h>
#include <SD.h>

EpubReaderEngine& EpubReaderEngine::getInstance() {
    static EpubReaderEngine instance;
    return instance;
}

bool EpubReaderEngine::openBook(const BookItem& book, int resumeChapter, int resumePage) {
    closeBook();
    _book = book;

    if (!parseOpfAndChapters()) {
        Serial.printf("[EpubReader] Failed to parse EPUB container/OPF: %s\n", _book.filepath.c_str());
        closeBook();
        return false;
    }

    if (_chapters.empty()) {
        Serial.println("[EpubReader] No reading chapters found in spine!");
        closeBook();
        return false;
    }

    _isOpen = true;
    if (resumeChapter < 0 || resumeChapter >= (int)_chapters.size()) {
        resumeChapter = 0;
    }

    if (!loadChapter(resumeChapter)) {
        Serial.printf("[EpubReader] Failed to load initial chapter %d\n", resumeChapter);
        closeBook();
        return false;
    }

    if (resumePage >= 0 && resumePage < (int)_chapterPages.size()) {
        _currentPageIndex = resumePage;
    } else {
        _currentPageIndex = 0;
    }

    return true;
}

void EpubReaderEngine::closeBook() {
    _isOpen = false;
    _chapters.clear();
    _chapterPages.clear();
    _opfPath = "";
    _opfDir = "";
    _currentChapterIndex = 0;
    _currentPageIndex = 0;
}

bool EpubReaderEngine::parseOpfAndChapters() {
    File file = StorageManager::getInstance().openFile(_book.filepath, FILE_READ);
    if (!file) return false;

    std::vector<ZipEntry> entries;
    if (!MiniZipReader::listEntries(file, entries)) {
        file.close();
        return false;
    }

    // 1. Locate META-INF/container.xml
    const ZipEntry* containerEntry = nullptr;
    for (const auto& e : entries) {
        if (e.filename.equalsIgnoreCase("META-INF/container.xml")) {
            containerEntry = &e;
            break;
        }
    }

    String opfPath = "";
    if (containerEntry) {
        std::vector<char> xmlData;
        if (MiniZipReader::extractFile(file, *containerEntry, xmlData)) {
            String cxml = String(xmlData.data());
            int fpIdx = cxml.indexOf("full-path=\"");
            if (fpIdx >= 0) {
                int fpEnd = cxml.indexOf("\"", fpIdx + 11);
                if (fpEnd > fpIdx) {
                    opfPath = cxml.substring(fpIdx + 11, fpEnd);
                }
            }
        }
    }

    // Fallback: look for any .opf entry
    if (opfPath.length() == 0) {
        for (const auto& e : entries) {
            if (e.filename.endsWith(".opf")) {
                opfPath = e.filename;
                break;
            }
        }
    }

    if (opfPath.length() == 0) {
        file.close();
        return false;
    }

    _opfPath = opfPath;
    int lastSlash = opfPath.lastIndexOf('/');
    _opfDir = (lastSlash >= 0) ? opfPath.substring(0, lastSlash + 1) : "";

    // 2. Read OPF file
    const ZipEntry* opfEntry = nullptr;
    for (const auto& e : entries) {
        if (e.filename.equalsIgnoreCase(opfPath)) {
            opfEntry = &e;
            break;
        }
    }

    if (!opfEntry) {
        file.close();
        return false;
    }

    std::vector<char> opfData;
    if (!MiniZipReader::extractFile(file, *opfEntry, opfData)) {
        file.close();
        return false;
    }
    file.close();

    String opfXml = String(opfData.data());

    // 3. Parse Manifest (map id -> href)
    struct ManifestItem {
        String id;
        String href;
    };
    std::vector<ManifestItem> manifest;

    int pos = 0;
    while ((pos = opfXml.indexOf("<item ", pos)) >= 0) {
        int tagEnd = opfXml.indexOf(">", pos);
        if (tagEnd < 0) break;
        String itemTag = opfXml.substring(pos, tagEnd + 1);

        String id = "";
        String href = "";

        int idPos = itemTag.indexOf("id=\"");
        if (idPos >= 0) {
            int idEnd = itemTag.indexOf("\"", idPos + 4);
            if (idEnd > idPos) id = itemTag.substring(idPos + 4, idEnd);
        }

        int hrefPos = itemTag.indexOf("href=\"");
        if (hrefPos >= 0) {
            int hrefEnd = itemTag.indexOf("\"", hrefPos + 6);
            if (hrefEnd > hrefPos) href = itemTag.substring(hrefPos + 6, hrefEnd);
        }

        if (id.length() > 0 && href.length() > 0) {
            ManifestItem mi;
            mi.id = id;
            mi.href = href;
            manifest.push_back(mi);
        }
        pos = tagEnd + 1;
    }

    // 4. Parse Spine (ordered reading flow)
    _chapters.clear();
    int spineStart = opfXml.indexOf("<spine");
    if (spineStart >= 0) {
        int spineEnd = opfXml.indexOf("</spine>", spineStart);
        if (spineEnd > spineStart) {
            int sPos = spineStart;
            while ((sPos = opfXml.indexOf("<itemref ", sPos)) >= 0 && sPos < spineEnd) {
                int tagEnd = opfXml.indexOf(">", sPos);
                if (tagEnd < 0 || tagEnd > spineEnd) break;
                String itemrefTag = opfXml.substring(sPos, tagEnd + 1);

                int idrefPos = itemrefTag.indexOf("idref=\"");
                if (idrefPos >= 0) {
                    int idrefEnd = itemrefTag.indexOf("\"", idrefPos + 7);
                    if (idrefEnd > idrefPos) {
                        String idref = itemrefTag.substring(idrefPos + 7, idrefEnd);
                        // Find href in manifest
                        for (const auto& mi : manifest) {
                            if (mi.id == idref) {
                                EpubChapter chap;
                                chap.id = mi.id;
                                chap.href = mi.href;
                                _chapters.push_back(chap);
                                break;
                            }
                        }
                    }
                }
                sPos = tagEnd + 1;
            }
        }
    }

    Serial.printf("[EpubReader] Parsed %d chapters from EPUB spine.\n", (int)_chapters.size());
    return !_chapters.empty();
}

String EpubReaderEngine::cleanHtmlText(const char* html, size_t len) {
    String out = "";
    if (!html || len == 0) return out;
    out.reserve(len / 2);

    size_t i = 0;
    bool inTag = false;
    bool skipContent = false;

    while (i < len) {
        char c = html[i];

        if (c == '<') {
            inTag = true;
            size_t rem = len - i;
            if (rem >= 6 && strncasecmp(&html[i], "<style", 6) == 0) skipContent = true;
            if (rem >= 7 && strncasecmp(&html[i], "<script", 7) == 0) skipContent = true;
            if (rem >= 7 && strncasecmp(&html[i], "</style", 7) == 0) skipContent = false;
            if (rem >= 8 && strncasecmp(&html[i], "</script", 8) == 0) skipContent = false;

            if ((rem >= 2 && strncasecmp(&html[i], "<p", 2) == 0) ||
                (rem >= 3 && strncasecmp(&html[i], "</p", 3) == 0) ||
                (rem >= 3 && strncasecmp(&html[i], "<br", 3) == 0) ||
                (rem >= 4 && strncasecmp(&html[i], "<div", 4) == 0) ||
                (rem >= 3 && strncasecmp(&html[i], "<h1", 3) == 0) ||
                (rem >= 3 && strncasecmp(&html[i], "<h2", 3) == 0) ||
                (rem >= 3 && strncasecmp(&html[i], "<h3", 3) == 0) ||
                (rem >= 3 && strncasecmp(&html[i], "<li", 3) == 0)) {
                if (out.length() > 0 && out.charAt(out.length() - 1) != '\n') {
                    out += '\n';
                }
            }
            i++;
            continue;
        }

        if (c == '>') {
            inTag = false;
            i++;
            continue;
        }

        if (!inTag && !skipContent) {
            if (c == '&') {
                size_t rem = len - i;
                if (rem >= 6 && strncmp(&html[i], "&quot;", 6) == 0) { out += '"'; i += 6; continue; }
                if (rem >= 6 && strncmp(&html[i], "&apos;", 6) == 0) { out += '\''; i += 6; continue; }
                if (rem >= 5 && strncmp(&html[i], "&amp;", 5) == 0)  { out += '&'; i += 5; continue; }
                if (rem >= 4 && strncmp(&html[i], "&lt;", 4) == 0)   { out += '<'; i += 4; continue; }
                if (rem >= 4 && strncmp(&html[i], "&gt;", 4) == 0)   { out += '>'; i += 4; continue; }
                if (rem >= 6 && strncmp(&html[i], "&nbsp;", 6) == 0) { out += ' '; i += 6; continue; }
            }
            if (c == '\r') {
                i++;
                continue;
            }
            out += c;
        }
        i++;
    }

    return out;
}

static String resolveZipPath(const String& baseDir, const String& relPath) {
    if (relPath.startsWith("/")) {
        return relPath.substring(1);
    }
    String combined = baseDir + relPath;
    std::vector<String> parts;
    int pos = 0;
    while (pos < (int)combined.length()) {
        int nextSlash = combined.indexOf('/', pos);
        String part = (nextSlash >= 0) ? combined.substring(pos, nextSlash) : combined.substring(pos);
        pos = (nextSlash >= 0) ? nextSlash + 1 : combined.length();
        if (part == "." || part.length() == 0) continue;
        if (part == "..") {
            if (!parts.empty()) parts.pop_back();
        } else {
            parts.push_back(part);
        }
    }
    String out = "";
    for (size_t i = 0; i < parts.size(); i++) {
        if (i > 0) out += "/";
        out += parts[i];
    }
    return out;
}

static String extractAttribute(const String& tag, const char* attrName) {
    String pattern = String(attrName) + "=";
    int pos = tag.indexOf(pattern);
    if (pos < 0) return "";
    pos += pattern.length();
    while (pos < (int)tag.length() && (tag.charAt(pos) == ' ' || tag.charAt(pos) == '\t')) pos++;
    char quote = tag.charAt(pos);
    if (quote == '"' || quote == '\'') {
        int end = tag.indexOf(quote, pos + 1);
        if (end > pos) {
            String val = tag.substring(pos + 1, end);
            int hash = val.indexOf('#');
            if (hash >= 0) val = val.substring(0, hash);
            val.trim();
            return val;
        }
    } else {
        int end = pos;
        while (end < (int)tag.length() && tag.charAt(end) != ' ' && tag.charAt(end) != '>' && tag.charAt(end) != '/') {
            end++;
        }
        String val = tag.substring(pos, end);
        int hash = val.indexOf('#');
        if (hash >= 0) val = val.substring(0, hash);
        val.trim();
        return val;
    }
    return "";
}

struct ChapterBlock {
    bool isImage = false;
    String text;
    String imagePath;

    ChapterBlock(bool img = false, const String& t = "", const String& p = "")
        : isImage(img), text(t), imagePath(p) {}
};

bool EpubReaderEngine::loadChapter(int chapterIndex) {
    if (chapterIndex < 0 || chapterIndex >= (int)_chapters.size()) return false;

    File file = StorageManager::getInstance().openFile(_book.filepath, FILE_READ);
    if (!file) return false;

    std::vector<ZipEntry> entries;
    if (!MiniZipReader::listEntries(file, entries)) {
        file.close();
        return false;
    }

    String fullHref = _opfDir + _chapters[chapterIndex].href;
    int hashPos = fullHref.indexOf('#');
    if (hashPos >= 0) fullHref = fullHref.substring(0, hashPos);

    const ZipEntry* targetEntry = nullptr;
    for (const auto& e : entries) {
        if (e.filename.equalsIgnoreCase(fullHref) || e.filename.equalsIgnoreCase(_chapters[chapterIndex].href)) {
            targetEntry = &e;
            break;
        }
    }

    if (!targetEntry) {
        file.close();
        return false;
    }

    std::vector<char> rawData;
    if (!MiniZipReader::extractFile(file, *targetEntry, rawData)) {
        file.close();
        return false;
    }
    file.close();

    // Calculate chapter base directory for resolving relative image links
    String chapterPath = targetEntry->filename;
    int lastSlash = chapterPath.lastIndexOf('/');
    String chapterBaseDir = (lastSlash >= 0) ? chapterPath.substring(0, lastSlash + 1) : "";

    // 1. Scan raw HTML and split into structured ChapterBlocks (text paragraphs and image references)
    std::vector<ChapterBlock> blocks;
    const char* html = rawData.data();
    size_t len = rawData.size();
    size_t i = 0;
    String curText = "";
    bool inTag = false;
    bool skipContent = false;

    while (i < len) {
        char c = html[i];

        if (c == '<') {
            inTag = true;
            size_t rem = len - i;

            // Check for image tags: <img or <image
            bool isImgTag = (rem >= 4 && strncasecmp(&html[i], "<img", 4) == 0);
            bool isSvgImg = (rem >= 6 && strncasecmp(&html[i], "<image", 6) == 0);

            if (isImgTag || isSvgImg) {
                // Find tag end '>'
                int tagEnd = -1;
                for (size_t k = i; k < len && k < i + 1024; k++) {
                    if (html[k] == '>') {
                        tagEnd = (int)k;
                        break;
                    }
                }
                if (tagEnd > 0) {
                    size_t tagLen = tagEnd - i + 1;
                    char tagBuf[tagLen + 1];
                    memcpy(tagBuf, &html[i], tagLen);
                    tagBuf[tagLen] = '\0';
                    String tagStr = String(tagBuf);

                    String src = extractAttribute(tagStr, "src");
                    if (src.length() == 0) src = extractAttribute(tagStr, "xlink:href");
                    if (src.length() == 0) src = extractAttribute(tagStr, "href");

                    if (src.length() > 0) {
                        // Flush any pending text before image
                        curText.trim();
                        if (curText.length() > 0) {
                            blocks.push_back({ false, curText, "" });
                            curText = "";
                        }

                        String fullImgPath = resolveZipPath(chapterBaseDir, src);
                        blocks.push_back({ true, "", fullImgPath });
                        Serial.printf("[EpubReader] Found chapter image: '%s' -> '%s'\n", src.c_str(), fullImgPath.c_str());
                    }

                    i = tagEnd + 1;
                    inTag = false;
                    continue;
                }
            }

            if (rem >= 6 && strncasecmp(&html[i], "<style", 6) == 0) skipContent = true;
            if (rem >= 7 && strncasecmp(&html[i], "<script", 7) == 0) skipContent = true;
            if (rem >= 7 && strncasecmp(&html[i], "</style", 7) == 0) skipContent = false;
            if (rem >= 8 && strncasecmp(&html[i], "</script", 8) == 0) skipContent = false;

            if ((rem >= 2 && strncasecmp(&html[i], "<p", 2) == 0) ||
                (rem >= 3 && strncasecmp(&html[i], "</p", 3) == 0) ||
                (rem >= 3 && strncasecmp(&html[i], "<br", 3) == 0) ||
                (rem >= 4 && strncasecmp(&html[i], "<div", 4) == 0) ||
                (rem >= 3 && strncasecmp(&html[i], "<h1", 3) == 0) ||
                (rem >= 3 && strncasecmp(&html[i], "<h2", 3) == 0) ||
                (rem >= 3 && strncasecmp(&html[i], "<h3", 3) == 0) ||
                (rem >= 3 && strncasecmp(&html[i], "<li", 3) == 0)) {
                if (curText.length() > 0 && curText.charAt(curText.length() - 1) != '\n') {
                    curText += '\n';
                }
            }
            i++;
            continue;
        }

        if (c == '>') {
            inTag = false;
            i++;
            continue;
        }

        if (!inTag && !skipContent) {
            if (c == '&') {
                size_t rem = len - i;
                if (rem >= 6 && strncmp(&html[i], "&quot;", 6) == 0) { curText += '"'; i += 6; continue; }
                if (rem >= 6 && strncmp(&html[i], "&apos;", 6) == 0) { curText += '\''; i += 6; continue; }
                if (rem >= 5 && strncmp(&html[i], "&amp;", 5) == 0)  { curText += '&'; i += 5; continue; }
                if (rem >= 4 && strncmp(&html[i], "&lt;", 4) == 0)   { curText += '<'; i += 4; continue; }
                if (rem >= 4 && strncmp(&html[i], "&gt;", 4) == 0)   { curText += '>'; i += 4; continue; }
                if (rem >= 6 && strncmp(&html[i], "&nbsp;", 6) == 0) { curText += ' '; i += 6; continue; }
            }
            if (c == '\r') {
                i++;
                continue;
            }
            curText += c;
        }
        i++;
    }

    curText.trim();
    if (curText.length() > 0) {
        blocks.push_back({ false, curText, "" });
    }

    // 2. Paginate structured blocks into RenderPages
    _chapterPages.clear();
    RenderPage curPage;
    curPage.page_index = 0;
    int currentY = ReaderLayout::MARGIN_TOP;
    const int maxY = ReaderLayout::MARGIN_TOP + ReaderLayout::CONTENT_HEIGHT;
    const int lineH = 24;
    const int paraGap = 8;

    for (const auto& blk : blocks) {
        if (blk.isImage) {
            // Determine image display height: full-page cover if page is empty, or standard inline image
            int imgH = (currentY == ReaderLayout::MARGIN_TOP) ? 460 : 260;
            if (currentY + imgH > maxY && !curPage.elements.empty()) {
                _chapterPages.push_back(curPage);
                curPage.elements.clear();
                curPage.page_index = (int)_chapterPages.size();
                currentY = ReaderLayout::MARGIN_TOP;
                imgH = 460;
            }

            RenderElement el;
            el.type = BLOCK_IMAGE;
            el.x = ReaderLayout::MARGIN_X;
            el.y = currentY;
            el.w = ReaderLayout::CONTENT_WIDTH;
            el.h = imgH;
            el.extra = blk.imagePath;
            curPage.elements.push_back(el);
            currentY += imgH + 12;
        } else {
            // Text Block: split into paragraphs by '\n' and measure
            int pos = 0;
            int textLen = blk.text.length();
            while (pos < textLen) {
                int nextNewline = blk.text.indexOf('\n', pos);
                String paragraph = (nextNewline >= 0) ? blk.text.substring(pos, nextNewline) : blk.text.substring(pos);
                pos = (nextNewline >= 0) ? nextNewline + 1 : textLen;

                paragraph.trim();
                if (paragraph.length() == 0) {
                    if (currentY > ReaderLayout::MARGIN_TOP && currentY + paraGap < maxY) {
                        currentY += paraGap;
                    }
                    continue;
                }

                std::vector<String> lines;
                ReaderLayout::measureTextLines(paragraph, 1, ReaderLayout::CONTENT_WIDTH, lines);

                for (const auto& line : lines) {
                    if (currentY + lineH > maxY) {
                        if (!curPage.elements.empty()) {
                            _chapterPages.push_back(curPage);
                            curPage.elements.clear();
                            curPage.page_index = (int)_chapterPages.size();
                            currentY = ReaderLayout::MARGIN_TOP;
                        }
                    }

                    RenderElement el;
                    el.type = BLOCK_PARAGRAPH;
                    el.x = ReaderLayout::MARGIN_X;
                    el.y = currentY;
                    el.w = ReaderLayout::CONTENT_WIDTH;
                    el.h = lineH;
                    el.text = line;
                    curPage.elements.push_back(el);

                    currentY += lineH;
                }
                currentY += paraGap;
            }
        }
    }

    if (!curPage.elements.empty()) {
        _chapterPages.push_back(curPage);
    }

    if (_chapterPages.empty()) {
        curPage.page_index = 0;
        _chapterPages.push_back(curPage);
    }

    _currentChapterIndex = chapterIndex;
    _currentPageIndex = 0;
    Serial.printf("[EpubReader] Chapter %d loaded, total %d pages.\n", chapterIndex, (int)_chapterPages.size());
    return true;
}

const RenderPage& EpubReaderEngine::getCurrentPage() const {
    if (_currentPageIndex >= 0 && _currentPageIndex < (int)_chapterPages.size()) {
        return _chapterPages[_currentPageIndex];
    }
    return _emptyPage;
}

bool EpubReaderEngine::nextPage() {
    if (!_isOpen) return false;

    if (_currentPageIndex + 1 < (int)_chapterPages.size()) {
        _currentPageIndex++;
        return true;
    }

    if (_currentChapterIndex + 1 < (int)_chapters.size()) {
        if (loadChapter(_currentChapterIndex + 1)) {
            _currentPageIndex = 0;
            return true;
        }
    }
    return false;
}

bool EpubReaderEngine::prevPage() {
    if (!_isOpen) return false;

    if (_currentPageIndex > 0) {
        _currentPageIndex--;
        return true;
    }

    if (_currentChapterIndex > 0) {
        if (loadChapter(_currentChapterIndex - 1)) {
            _currentPageIndex = std::max(0, (int)_chapterPages.size() - 1);
            return true;
        }
    }
    return false;
}

bool EpubReaderEngine::hasNext() const {
    if (_currentPageIndex + 1 < (int)_chapterPages.size()) return true;
    return (_currentChapterIndex + 1 < (int)_chapters.size());
}

bool EpubReaderEngine::hasPrev() const {
    if (_currentPageIndex > 0) return true;
    return (_currentChapterIndex > 0);
}

float EpubReaderEngine::getProgress() const {
    if (_chapters.empty()) return 0.0f;
    float chapProgress = (float)_currentChapterIndex / (float)_chapters.size();
    if (!_chapterPages.empty()) {
        float inChap = (float)(_currentPageIndex + 1) / (float)_chapterPages.size();
        chapProgress += (inChap / (float)_chapters.size());
    }
    if (chapProgress > 1.0f) chapProgress = 1.0f;
    return chapProgress;
}

String EpubReaderEngine::getCurrentChapterTitle() const {
    if (_currentChapterIndex >= 0 && _currentChapterIndex < (int)_chapters.size()) {
        if (_chapters[_currentChapterIndex].title.length() > 0) {
            return _chapters[_currentChapterIndex].title;
        }
        return "第 " + String(_currentChapterIndex + 1) + " 章";
    }
    return "";
}
