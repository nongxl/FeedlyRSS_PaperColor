#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <FS.h>
#include <map>
#include <vector>
#include <esp_heap_caps.h>

struct AssetDim {
    uint16_t width = 0;
    uint16_t height = 0;
};

struct SpiRamJsonAllocator : ArduinoJson::Allocator {
    void* allocate(size_t size) override {
        void* ptr = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!ptr) ptr = malloc(size);
        return ptr;
    }
    void deallocate(void* pointer) override {
        heap_caps_free(pointer);
    }
    void* reallocate(void* ptr, size_t new_size) override {
        void* nptr = heap_caps_realloc(ptr, new_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!nptr) nptr = realloc(ptr, new_size);
        return nptr;
    }
};

enum BlockType {
    BLOCK_HEADING,
    BLOCK_PARAGRAPH,
    BLOCK_IMAGE,
    BLOCK_QUOTE,
    BLOCK_LIST,
    BLOCK_CODE,
    BLOCK_HR,
    BLOCK_EXTERNAL_MEDIA,
    BLOCK_UNKNOWN
};

struct ContentBlock {
    BlockType type = BLOCK_UNKNOWN;
    String text;
    int level = 1;                     // For Heading (1-6)
    uint32_t asset_id = 0;              // For Image / ExternalMedia
    String caption;
    String code_language;
    std::vector<String> list_items;
    String url;
};

struct ArticleMetadata {
    uint32_t article_id = 0;
    uint32_t feed_id = 0;
    String feed_title;
    String title;
    String author;
    String published_at;
    String content_hash;
    int estimated_reading_minutes = 1;
    int word_count = 0;
    bool is_starred = false;
    float progress = 0.0f;
    String reading_state = "NEW";      // "NEW", "IN_PROGRESS", "READ"
};

struct ArticleDetail {
    ArticleMetadata meta;
    std::vector<ContentBlock> blocks;

    bool parseFromDoc(JsonVariantConst doc) {
        meta.article_id = doc["id"] | doc["article_id"] | 0;
        meta.title = doc["title"] | "";
        meta.author = doc["author"] | "";
        meta.feed_title = doc["source_name"] | doc["feed_title"] | "";
        meta.published_at = doc["published_at"] | "";
        meta.estimated_reading_minutes = doc["estimated_reading_minutes"] | 1;
        meta.word_count = doc["word_count"] | 0;
        meta.content_hash = doc["checksum"] | doc["content_hash"] | "";

        blocks.clear();
        JsonArrayConst blocksArr = doc["content_blocks"].as<JsonArrayConst>();
        if (blocksArr.isNull() || blocksArr.size() == 0) {
            blocksArr = doc["blocks"].as<JsonArrayConst>();
        }

        for (JsonObjectConst b : blocksArr) {
            ContentBlock block;
            String typeStr = b["type"] | "";
            if (typeStr == "heading") {
                block.type = BLOCK_HEADING;
                block.level = b["level"] | 2;
                block.text = b["text"] | "";
            } else if (typeStr == "paragraph") {
                block.type = BLOCK_PARAGRAPH;
                block.text = b["text"] | "";
            } else if (typeStr == "image") {
                block.type = BLOCK_IMAGE;
                block.asset_id = b["asset_id"] | 0;
                block.caption = b["caption"] | "";
                block.url = b["src"] | b["url"] | "";
                if (block.asset_id == 0 && block.url.length() > 0) {
                    int assetIdx = block.url.indexOf("/assets/");
                    if (assetIdx >= 0) {
                        String idStr = block.url.substring(assetIdx + 8);
                        int endSlash = idStr.indexOf('/');
                        if (endSlash >= 0) idStr = idStr.substring(0, endSlash);
                        block.asset_id = idStr.toInt();
                    }
                }
            } else if (typeStr == "quote") {
                block.type = BLOCK_QUOTE;
                block.text = b["text"] | "";
            } else if (typeStr == "list") {
                block.type = BLOCK_LIST;
                JsonArrayConst items = b["items"].as<JsonArrayConst>();
                for (JsonVariantConst v : items) {
                    block.list_items.push_back(v.as<String>());
                }
            } else if (typeStr == "code") {
                block.type = BLOCK_CODE;
                block.text = b["code"] | b["text"] | "";
                block.code_language = b["language"] | "";
            } else if (typeStr == "hr" || typeStr == "horizontal_rule") {
                block.type = BLOCK_HR;
            } else if (typeStr == "external_media") {
                block.type = BLOCK_EXTERNAL_MEDIA;
                block.asset_id = b["asset_id"] | 0;
                block.caption = b["caption"] | "";
                block.url = b["url"] | "";
                block.text = b["title"] | b["text"] | "";
            }
            if (block.type != BLOCK_UNKNOWN) {
                blocks.push_back(block);
            }
        }

        // Fallback: If no structured blocks were parsed but summary exists, create a paragraph
        if (blocks.empty()) {
            String summaryStr = doc["summary"] | "";
            if (summaryStr.length() > 0) {
                ContentBlock fbBlock;
                fbBlock.type = BLOCK_PARAGRAPH;
                fbBlock.text = summaryStr;
                blocks.push_back(fbBlock);
            }
        }

        int imgCount = 0;
        int resolvedAssetCount = 0;
        for (const auto& blk : blocks) {
            if (blk.type == BLOCK_IMAGE) {
                imgCount++;
                if (blk.asset_id > 0) resolvedAssetCount++;
            }
        }
        Serial.printf("[ArticleModel] Parsed article %u ('%s'): %u blocks (%d images, %d local assets).\n",
                      meta.article_id, meta.title.c_str(), (unsigned)blocks.size(), imgCount, resolvedAssetCount);
        return true;
    }

    bool parseFromBuffer(const char* buf, size_t len) {
        SpiRamJsonAllocator allocator;
        JsonDocument doc(&allocator);
        DeserializationError err = deserializeJson(doc, buf, len);
        if (err) {
            Serial.printf("[ArticleModel] Buffer JSON parse error: %s (len=%u)\n", err.c_str(), (unsigned)len);
            return false;
        }
        return parseFromDoc(doc);
    }

    bool parseFromFile(File& file) {
        size_t sz = file.size();
        if (sz == 0) {
            Serial.println("[ArticleModel] Article file is empty.");
            return false;
        }
        char* buf = (char*)heap_caps_malloc(sz + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!buf) buf = (char*)malloc(sz + 1);
        if (!buf) {
            Serial.printf("[ArticleModel] Failed to allocate %u bytes, falling back to stream parse.\n", (unsigned)(sz + 1));
            return parseFromStream(file);
        }
        size_t readBytes = file.read((uint8_t*)buf, sz);
        buf[readBytes] = '\0';
        bool ok = parseFromBuffer(buf, readBytes);
        heap_caps_free(buf);
        return ok;
    }

    bool parseFromStream(Stream& stream) {
        SpiRamJsonAllocator allocator;
        JsonDocument doc(&allocator);
        DeserializationError err = deserializeJson(doc, stream);
        if (err) {
            Serial.printf("[ArticleModel] Stream JSON parse error: %s\n", err.c_str());
            return false;
        }
        return parseFromDoc(doc);
    }

    bool parseFromJson(const String& jsonStr) {
        SpiRamJsonAllocator allocator;
        JsonDocument doc(&allocator);
        DeserializationError err = deserializeJson(doc, jsonStr);
        if (err) {
            Serial.printf("[ArticleModel] JSON parse error: %s (input len=%u)\n", err.c_str(), (unsigned)jsonStr.length());
            return false;
        }
        return parseFromDoc(doc);
    }
};

struct ManifestItemBrief {
    uint32_t article_id = 0;
    uint32_t feed_id = 0;
    String feed_title;
    String title;
    int estimated_reading_minutes = 1;
    String published_at;
    String state = "NEW";
    bool is_saved = false;
    float progress = 0.0f;
    uint32_t cover_asset_id = 0;
};

struct MagazineCatalog {
    String manifest_version;
    String updated_at;
    int total_articles = 0;
    int total_reading_minutes = 0;
    std::vector<ManifestItemBrief> articles;
    std::map<uint32_t, AssetDim> asset_dims;

    bool parseFromDoc(JsonVariantConst doc) {
        articles.clear();
        asset_dims.clear();
        total_reading_minutes = 0;

        manifest_version = doc["manifest_version"] | "";
        updated_at = doc["updated_at"] | "";

        JsonArrayConst artArr = doc["articles"].as<JsonArrayConst>();
        total_articles = artArr.size();

        for (JsonObjectConst o : artArr) {
            ManifestItemBrief item;
            item.article_id = o["article_id"] | 0;
            item.feed_id = o["feed_id"] | 0;
            item.feed_title = o["feed_title"] | "";
            item.title = o["title"] | "";
            item.estimated_reading_minutes = o["estimated_reading_minutes"] | 1;
            item.published_at = o["published_at"] | "";

            total_reading_minutes += item.estimated_reading_minutes;

            JsonArrayConst assets = o["assets"].as<JsonArrayConst>();
            for (JsonObjectConst a : assets) {
                uint32_t astId = a["asset_id"] | 0;
                uint16_t w = (uint16_t)(a["width"] | 0);
                uint16_t h = (uint16_t)(a["height"] | 0);
                if (astId > 0 && w > 0 && h > 0) {
                    asset_dims[astId] = {w, h};
                }
                if (item.cover_asset_id == 0) {
                    String atype = a["asset_type"] | "";
                    if (atype == "cover" || atype == "inline_image") {
                        item.cover_asset_id = astId;
                    }
                }
            }
            articles.push_back(item);
        }
        return true;
    }

    bool parseFromFile(File& file) {
        size_t sz = file.size();
        if (sz == 0) return false;
        char* buf = (char*)heap_caps_malloc(sz + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!buf) buf = (char*)malloc(sz + 1);
        if (!buf) {
            return parseFromStream(file);
        }
        size_t readBytes = file.read((uint8_t*)buf, sz);
        buf[readBytes] = '\0';
        SpiRamJsonAllocator allocator;
        JsonDocument doc(&allocator);
        DeserializationError err = deserializeJson(doc, buf, readBytes);
        heap_caps_free(buf);
        if (err) {
            Serial.printf("[Catalog] Buffer JSON parse error: %s\n", err.c_str());
            return false;
        }
        return parseFromDoc(doc);
    }

    bool parseFromStream(Stream& stream) {
        SpiRamJsonAllocator allocator;
        JsonDocument doc(&allocator);
        DeserializationError err = deserializeJson(doc, stream);
        if (err) {
            Serial.printf("[Catalog] Stream JSON parse error: %s\n", err.c_str());
            return false;
        }
        return parseFromDoc(doc);
    }

    bool parseFromJson(const String& jsonStr) {
        SpiRamJsonAllocator allocator;
        JsonDocument doc(&allocator);
        DeserializationError err = deserializeJson(doc, jsonStr);
        if (err) return false;
        return parseFromDoc(doc);
    }
};

