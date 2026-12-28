#pragma once

#include <Arduino.h>
#include <FS.h>
#include <vector>
#if __has_include(<miniz.h>)
#include <miniz.h>
#elif __has_include(<rom/miniz.h>)
#include <rom/miniz.h>
#elif __has_include(<esp32s3/rom/miniz.h>)
#include <esp32s3/rom/miniz.h>
#endif

struct ZipEntry {
    String filename;
    uint16_t method = 0; // 0 = stored, 8 = deflated
    uint32_t compSize = 0;
    uint32_t uncompSize = 0;
    uint32_t localHeaderOffset = 0;
};

class MiniZipReader {
public:
    static bool listEntries(File& file, std::vector<ZipEntry>& outEntries) {
        outEntries.clear();
        if (!file) return false;

        size_t fileSize = file.size();
        if (fileSize < 22) return false;

        // Search for End of Central Directory (EOCD) signature 0x06054b50
        size_t searchLen = std::min((size_t)1024, fileSize);
        std::vector<uint8_t> buf(searchLen);
        file.seek(fileSize - searchLen);
        if (file.read(buf.data(), searchLen) != searchLen) return false;

        int eocdOffset = -1;
        for (int i = (int)searchLen - 22; i >= 0; i--) {
            if (buf[i] == 0x50 && buf[i+1] == 0x4B && buf[i+2] == 0x05 && buf[i+3] == 0x06) {
                eocdOffset = i;
                break;
            }
        }
        if (eocdOffset < 0) return false;

        const uint8_t* p = &buf[eocdOffset];
        uint16_t totalEntries = p[10] | (p[11] << 8);
        uint32_t cdOffset = p[16] | (p[17] << 8) | (p[18] << 16) | (p[19] << 24);

        if (cdOffset >= fileSize) return false;

        file.seek(cdOffset);
        for (uint16_t i = 0; i < totalEntries; i++) {
            uint8_t h[46];
            if (file.read(h, 46) != 46) break;
            if (h[0] != 0x50 || h[1] != 0x4B || h[2] != 0x01 || h[3] != 0x02) break;

            uint16_t method = h[10] | (h[11] << 8);
            uint32_t compSize = h[20] | (h[21] << 8) | (h[22] << 16) | (h[23] << 24);
            uint32_t uncompSize = h[24] | (h[25] << 8) | (h[26] << 16) | (h[27] << 24);
            uint16_t nameLen = h[28] | (h[29] << 8);
            uint16_t extraLen = h[30] | (h[31] << 8);
            uint16_t commLen = h[32] | (h[33] << 8);
            uint32_t locOffset = h[42] | (h[43] << 8) | (h[44] << 16) | (h[45] << 24);

            std::vector<char> nameBuf(nameLen + 1);
            file.read((uint8_t*)nameBuf.data(), nameLen);
            nameBuf[nameLen] = '\0';

            // Skip extra & comment
            if (extraLen + commLen > 0) {
                file.seek(file.position() + extraLen + commLen);
            }

            ZipEntry entry;
            entry.filename = String(nameBuf.data());
            entry.method = method;
            entry.compSize = compSize;
            entry.uncompSize = uncompSize;
            entry.localHeaderOffset = locOffset;
            outEntries.push_back(entry);
        }

        return !outEntries.empty();
    }

    static bool extractFile(File& file, const ZipEntry& entry, std::vector<char>& outData) {
        if (!file || entry.uncompSize == 0) return false;

        // Cap safety at 1MB per uncompressed file
        if (entry.uncompSize > 1048576) return false;

        file.seek(entry.localHeaderOffset);
        uint8_t locHeader[30];
        if (file.read(locHeader, 30) != 30) return false;
        if (locHeader[0] != 0x50 || locHeader[1] != 0x4B || locHeader[2] != 0x03 || locHeader[3] != 0x04) return false;

        uint16_t nameLen = locHeader[26] | (locHeader[27] << 8);
        uint16_t extraLen = locHeader[28] | (locHeader[29] << 8);
        file.seek(entry.localHeaderOffset + 30 + nameLen + extraLen);

        outData.resize(entry.uncompSize + 1);

        if (entry.method == 0) {
            // Stored uncompressed
            if (file.read((uint8_t*)outData.data(), entry.uncompSize) != entry.uncompSize) return false;
            outData[entry.uncompSize] = '\0';
            return true;
        } else if (entry.method == 8) {
            // Deflated: read compressed data then decompress via tinfl using HEAP-allocated decompressor
            std::vector<uint8_t> compBuf(entry.compSize);
            if (file.read(compBuf.data(), entry.compSize) != entry.compSize) return false;

            // CRITICAL: Allocate tinfl_decompressor on heap instead of stack!
            // tinfl_decompressor is ~11KB in size, which overflows default 8KB loopTask stack!
            tinfl_decompressor* decomp = (tinfl_decompressor*)malloc(sizeof(tinfl_decompressor));
            if (!decomp) return false;

            tinfl_init(decomp);
            size_t in_len = entry.compSize;
            size_t out_len = entry.uncompSize;

            tinfl_status status = tinfl_decompress(
                decomp,
                (const mz_uint8*)compBuf.data(),
                &in_len,
                (mz_uint8*)outData.data(),
                (mz_uint8*)outData.data(),
                &out_len,
                TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF
            );

            if (status != TINFL_STATUS_DONE) {
                // Try with zlib header flag
                tinfl_init(decomp);
                in_len = entry.compSize;
                out_len = entry.uncompSize;
                status = tinfl_decompress(
                    decomp,
                    (const mz_uint8*)compBuf.data(),
                    &in_len,
                    (mz_uint8*)outData.data(),
                    (mz_uint8*)outData.data(),
                    &out_len,
                    TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF
                );
            }

            free(decomp);

            if (status != TINFL_STATUS_DONE) {
                return false;
            }

            outData[out_len] = '\0';
            return true;
        }

        return false;
    }
};
