#include "ReaderLayout.h"
#include "StorageManager.h"

int ReaderLayout::measureTextLines(const String& text, int fontSize, int maxWidth, std::vector<String>& outLines) {
    if (text.length() == 0) return 0;

    // Exact pixel metrics for M5GFX fonts:
    // fontSize=1: efontCN_14 (7/14), fontSize=2: efontCN_16_b (9/16), fontSize=3: efontCN_16 (8/16)
    const int asciiW = (fontSize == 2) ? 9 : ((fontSize == 3) ? 8 : 7);
    const int cjkW   = (fontSize >= 2) ? 16 : 14;
    const int safeMaxW = (maxWidth > 32) ? maxWidth : 32;

    const int len = text.length();
    int start = 0;

    while (start < len) {
        if (text.charAt(start) == '\r') {
            start++;
            continue;
        }
        if (text.charAt(start) == '\n') {
            outLines.push_back("");
            start++;
            continue;
        }

        int pos = start;
        int linePx = 0;
        int lastBreakableSpace = -1;

        while (pos < len) {
            uint8_t c = (uint8_t)text.charAt(pos);
            if (c == '\r') {
                pos++;
                continue;
            }
            if (c == '\n') {
                break;
            }

            int charBytes = 1;
            int charW = asciiW;
            if ((c & 0x80) != 0) {
                if ((c & 0xE0) == 0xC0) charBytes = 2;
                else if ((c & 0xF0) == 0xE0) charBytes = 3;
                else if ((c & 0xF8) == 0xF0) charBytes = 4;
                if (pos + charBytes > len) charBytes = len - pos;
                charW = cjkW;
            }

            if (linePx + charW > safeMaxW && pos > start) {
                break;
            }

            if (c == ' ') {
                lastBreakableSpace = pos;
            }

            linePx += charW;
            pos += charBytes;
        }

        if (pos < len && text.charAt(pos) == '\n') {
            outLines.push_back(text.substring(start, pos));
            start = pos + 1;
            continue;
        }

        if (pos >= len) {
            outLines.push_back(text.substring(start));
            break;
        }

        // Prefer breaking at last ASCII space if it's in the latter half of the line
        if (lastBreakableSpace > start + ((pos - start) / 2)) {
            outLines.push_back(text.substring(start, lastBreakableSpace));
            start = lastBreakableSpace + 1;
        } else {
            outLines.push_back(text.substring(start, pos));
            start = pos;
        }
    }
    return outLines.size();
}

std::vector<RenderPage> ReaderLayout::paginate(
    const ArticleDetail& article,
    const std::map<uint32_t, AssetDim>* assetDims
) {
    std::vector<RenderPage> pages;
    RenderPage currentPage;
    currentPage.page_index = 0;

    int currentY = MARGIN_TOP;

    auto pushNewPage = [&]() {
        if (!currentPage.elements.empty()) {
            pages.push_back(currentPage);
            currentPage.elements.clear();
            currentPage.page_index = pages.size();
            currentY = MARGIN_TOP;
        }
    };

    // 1. First Page: Render Article Main Title & Header Metadata
    {
        // Big Title
        std::vector<String> titleLines;
        measureTextLines(article.meta.title, 2, CONTENT_WIDTH, titleLines);
        for (const auto& line : titleLines) {
            if (currentY + 28 > (MARGIN_TOP + CONTENT_HEIGHT)) {
                pushNewPage();
            }
            RenderElement el;
            el.type = BLOCK_HEADING;
            el.level = 1;
            el.x = MARGIN_X;
            el.y = currentY;
            el.w = CONTENT_WIDTH;
            el.h = 28;
            el.text = line;
            currentPage.elements.push_back(el);
            currentY += 28;
        }
        currentY += 6;

        // Meta (Author & Feed & Read Time)
        String metaLine = article.meta.feed_title;
        if (article.meta.author.length() > 0) metaLine += " · " + article.meta.author;
        metaLine += " · " + String(article.meta.estimated_reading_minutes) + " min read";

        RenderElement metaEl;
        metaEl.type = BLOCK_PARAGRAPH;
        metaEl.level = 0;
        metaEl.x = MARGIN_X;
        metaEl.y = currentY;
        metaEl.w = CONTENT_WIDTH;
        metaEl.h = 20;
        metaEl.text = metaLine;
        currentPage.elements.push_back(metaEl);
        currentY += 24;

        // Separator HR
        RenderElement hrEl;
        hrEl.type = BLOCK_HR;
        hrEl.x = MARGIN_X;
        hrEl.y = currentY;
        hrEl.w = CONTENT_WIDTH;
        hrEl.h = 2;
        currentPage.elements.push_back(hrEl);
        currentY += 12;
    }

    // 2. Process Content Blocks
    for (const auto& block : article.blocks) {
        switch (block.type) {
            case BLOCK_HEADING: {
                int lineH = (block.level <= 2) ? 26 : 22;
                int fSize = (block.level <= 2) ? 2 : 1;
                std::vector<String> hLines;
                measureTextLines(block.text, fSize, CONTENT_WIDTH, hLines);

                // Heading orphan protection: if not enough space for heading + 2 lines, push new page
                if (currentY + (int)hLines.size() * lineH + 40 > (MARGIN_TOP + CONTENT_HEIGHT)) {
                    pushNewPage();
                }

                currentY += 8;
                for (const auto& hl : hLines) {
                    RenderElement el;
                    el.type = BLOCK_HEADING;
                    el.level = block.level;
                    el.x = MARGIN_X;
                    el.y = currentY;
                    el.w = CONTENT_WIDTH;
                    el.h = lineH;
                    el.text = hl;
                    currentPage.elements.push_back(el);
                    currentY += lineH;
                }
                currentY += 6;
                break;
            }

            case BLOCK_PARAGRAPH: {
                std::vector<String> pLines;
                measureTextLines(block.text, 3, CONTENT_WIDTH, pLines);
                int lineH = 23;

                for (const auto& pl : pLines) {
                    if (currentY + lineH > (MARGIN_TOP + CONTENT_HEIGHT)) {
                        pushNewPage();
                    }
                    RenderElement el;
                    el.type = BLOCK_PARAGRAPH;
                    el.level = 1; // Regular 16px body text
                    el.x = MARGIN_X;
                    el.y = currentY;
                    el.w = CONTENT_WIDTH;
                    el.h = lineH;
                    el.text = pl;
                    currentPage.elements.push_back(el);
                    currentY += lineH;
                }
                currentY += 8; // Paragraph bottom spacing
                break;
            }

            case BLOCK_QUOTE: {
                std::vector<String> qLines;
                measureTextLines(block.text, 3, CONTENT_WIDTH - 20, qLines);
                int lineH = 23;

                currentY += 6;
                int blockStart = currentY;
                for (const auto& ql : qLines) {
                    if (currentY + lineH > (MARGIN_TOP + CONTENT_HEIGHT)) {
                        pushNewPage();
                        blockStart = currentY;
                    }
                    RenderElement el;
                    el.type = BLOCK_QUOTE;
                    el.x = MARGIN_X + 16;
                    el.y = currentY;
                    el.w = CONTENT_WIDTH - 16;
                    el.h = lineH;
                    el.text = ql;
                    currentPage.elements.push_back(el);
                    currentY += lineH;
                }
                currentY += 8;
                break;
            }

            case BLOCK_LIST: {
                for (const auto& item : block.list_items) {
                    std::vector<String> itemLines;
                    measureTextLines(item, 3, CONTENT_WIDTH - 20, itemLines);
                    int lineH = 23;

                    for (size_t li = 0; li < itemLines.size(); li++) {
                        if (currentY + lineH > (MARGIN_TOP + CONTENT_HEIGHT)) {
                            pushNewPage();
                        }
                        RenderElement el;
                        el.type = BLOCK_LIST;
                        el.x = MARGIN_X + 16;
                        el.y = currentY;
                        el.w = CONTENT_WIDTH - 16;
                        el.h = lineH;
                        el.text = (li == 0 ? "• " : "  ") + itemLines[li];
                        currentPage.elements.push_back(el);
                        currentY += lineH;
                    }
                    currentY += 3;
                }
                currentY += 6;
                break;
            }

            case BLOCK_CODE: {
                std::vector<String> cLines;
                measureTextLines(block.text, 1, CONTENT_WIDTH - 16, cLines);
                int lineH = 18;

                currentY += 6;
                for (const auto& cl : cLines) {
                    if (currentY + lineH > (MARGIN_TOP + CONTENT_HEIGHT)) {
                        pushNewPage();
                    }
                    RenderElement el;
                    el.type = BLOCK_CODE;
                    el.x = MARGIN_X + 8;
                    el.y = currentY;
                    el.w = CONTENT_WIDTH - 16;
                    el.h = lineH;
                    el.text = cl;
                    currentPage.elements.push_back(el);
                    currentY += lineH;
                }
                currentY += 8;
                break;
            }

            case BLOCK_IMAGE: {
                bool hasLocalAsset = false;
                uint32_t imgW = 0, imgRawH = 0;

                // Fast path: use cached asset dimensions from manifest.json (zero SD card I/O!)
                if (block.asset_id > 0 && assetDims != nullptr) {
                    auto it = assetDims->find(block.asset_id);
                    if (it != assetDims->end() && it->second.width > 0 && it->second.height > 0) {
                        hasLocalAsset = true;
                        imgW = it->second.width;
                        imgRawH = it->second.height;
                    }
                }

                // Fallback path: inspect SD card file header only when manifest dim cache missed
                if (!hasLocalAsset && block.asset_id > 0) {
                    StorageManager& storage = StorageManager::getInstance();
                    String assetPath = storage.getAssetPath(block.asset_id);
                    if (storage.fileExists(assetPath)) {
                        hasLocalAsset = true;
                        File imgFile = SD.open(assetPath.c_str(), FILE_READ);
                        if (imgFile) {
                            uint8_t hdr[24] = {0};
                            size_t r = imgFile.read(hdr, 24);
                            if (r == 24 && hdr[0] == 0x89 && hdr[1] == 'P' && hdr[2] == 'N' && hdr[3] == 'G') {
                                imgW = ((uint32_t)hdr[16] << 24) | ((uint32_t)hdr[17] << 16) | ((uint32_t)hdr[18] << 8) | hdr[19];
                                imgRawH = ((uint32_t)hdr[20] << 24) | ((uint32_t)hdr[21] << 16) | ((uint32_t)hdr[22] << 8) | hdr[23];
                            } else if (r >= 4 && hdr[0] == 0xFF && hdr[1] == 0xD8) {
                                // Lightweight JPEG SOF0/SOF2 parser (scan first 16KB for dimensions)
                                imgFile.seek(2);
                                size_t scanned = 2;
                                while (imgFile.available() && scanned < 16384) {
                                    int b = imgFile.read();
                                    scanned++;
                                    if (b != 0xFF) continue;
                                    int marker = imgFile.read();
                                    scanned++;
                                    while (marker == 0xFF && imgFile.available()) {
                                        marker = imgFile.read();
                                        scanned++;
                                    }
                                    if (marker < 0 || marker == 0xD9 || marker == 0xDA) break;
                                    if (marker == 0xC0 || marker == 0xC1 || marker == 0xC2) {
                                        uint8_t sof[7] = {0};
                                        if (imgFile.read(sof, 7) == 7) {
                                            imgRawH = ((uint32_t)sof[3] << 8) | sof[4];
                                            imgW    = ((uint32_t)sof[5] << 8) | sof[6];
                                        }
                                        break;
                                    } else {
                                        uint8_t lenBuf[2] = {0};
                                        if (imgFile.read(lenBuf, 2) != 2) break;
                                        uint16_t segLen = ((uint16_t)lenBuf[0] << 8) | lenBuf[1];
                                        if (segLen < 2) break;
                                        imgFile.seek(imgFile.position() + segLen - 2);
                                        scanned += segLen;
                                    }
                                }
                            }
                            imgFile.close();
                        }
                    }
                }

                if (hasLocalAsset) {
                    int imgH = 200;
                    if (imgW > 0 && imgRawH > 0) {
                        const float maxImgH = 480.0f;
                        float scale = std::min(1.0f, std::min((float)CONTENT_WIDTH / (float)imgW, maxImgH / (float)imgRawH));
                        imgH = std::max(64, (int)(imgRawH * scale));
                    }

                    int captionH = (block.caption.length() > 0) ? 22 : 0;
                    int totalBlockH = imgH + captionH;
                    if (currentY + totalBlockH > (MARGIN_TOP + CONTENT_HEIGHT)) {
                        pushNewPage();
                    }
                    RenderElement el;
                    el.type = BLOCK_IMAGE;
                    el.x = MARGIN_X;
                    el.y = currentY;
                    el.w = CONTENT_WIDTH;
                    el.h = imgH;
                    el.asset_id = block.asset_id;
                    el.caption = block.caption;
                    currentPage.elements.push_back(el);
                    currentY += totalBlockH + 10;
                } else if (block.caption.length() > 0) {
                    // Graceful degradation: Display only compact caption without 180px blank box
                    std::vector<String> capLines;
                    measureTextLines("[图: " + block.caption + "]", 1, CONTENT_WIDTH, capLines);
                    for (const auto& cl : capLines) {
                        if (currentY + 20 > (MARGIN_TOP + CONTENT_HEIGHT)) {
                            pushNewPage();
                        }
                        RenderElement el;
                        el.type = BLOCK_PARAGRAPH;
                        el.level = 0; // Blue subtitle/caption accent
                        el.x = MARGIN_X;
                        el.y = currentY;
                        el.w = CONTENT_WIDTH;
                        el.h = 20;
                        el.text = cl;
                        currentPage.elements.push_back(el);
                        currentY += 20;
                    }
                    currentY += 4;
                }
                break;
            }

            case BLOCK_EXTERNAL_MEDIA: {
                int mediaH = 160;
                if (currentY + mediaH > (MARGIN_TOP + CONTENT_HEIGHT)) {
                    pushNewPage();
                }
                RenderElement el;
                el.type = BLOCK_EXTERNAL_MEDIA;
                el.x = MARGIN_X;
                el.y = currentY;
                el.w = CONTENT_WIDTH;
                el.h = mediaH;
                el.asset_id = block.asset_id;
                el.text = block.text;
                el.caption = block.caption;
                el.extra = block.url;
                currentPage.elements.push_back(el);
                currentY += mediaH + 10;
                break;
            }

            case BLOCK_HR: {
                if (currentY + 12 > (MARGIN_TOP + CONTENT_HEIGHT)) {
                    pushNewPage();
                }
                RenderElement el;
                el.type = BLOCK_HR;
                el.x = MARGIN_X;
                el.y = currentY;
                el.w = CONTENT_WIDTH;
                el.h = 2;
                currentPage.elements.push_back(el);
                currentY += 12;
                break;
            }

            default:
                break;
        }
    }

    if (!currentPage.elements.empty()) {
        pages.push_back(currentPage);
    }
    return pages;
}

