#pragma once

#include <Arduino.h>
#include <map>
#include <vector>
#include "ArticleModel.h"

struct RenderElement {
    BlockType type = BLOCK_PARAGRAPH;
    int x = 0;
    int y = 0;
    int w = 368;
    int h = 20;
    String text;
    int level = 1;
    uint32_t asset_id = 0;
    String caption;
    String extra;
};

struct RenderPage {
    int page_index = 0;
    std::vector<RenderElement> elements;
};

class ReaderLayout {
public:
    static const int SCREEN_WIDTH = 400;
    static const int SCREEN_HEIGHT = 600;
    static const int MARGIN_X = 16;
    static const int MARGIN_TOP = 40;
    static const int MARGIN_BOTTOM = 30;
    static const int CONTENT_WIDTH = 368;
    static const int CONTENT_HEIGHT = 530; // 600 - 40 - 30

    static std::vector<RenderPage> paginate(
        const ArticleDetail& article,
        const std::map<uint32_t, AssetDim>* assetDims = nullptr
    );
    static int measureTextLines(const String& text, int fontSize, int maxWidth, std::vector<String>& outLines);
};
