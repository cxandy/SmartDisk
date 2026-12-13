#pragma once
/* Pure C checks shared by the HTTP handlers and host tests. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline int web_hex(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static inline bool web_url_decode(const char *in, char *out, size_t capacity)
{
    size_t used = 0;
    while (*in) {
        unsigned char c = (unsigned char)*in++;
        if (c == '%') {
            if (!in[0] || !in[1]) return false;
            int hi = web_hex(in[0]), lo = web_hex(in[1]);
            if (hi < 0 || lo < 0) return false;
            c = (unsigned char)((hi << 4) | lo);
            in += 2;
        } else if (c == '+') c = ' ';
        if (!c || used + 1 >= capacity) return false;
        out[used++] = (char)c;
    }
    if (!capacity) return false;
    out[used] = 0;
    return true;
}

/* Accept valid Unicode scalar values; count FAT LFN's UTF-16 code units. */
static inline bool web_utf8_component(const unsigned char *p, size_t n)
{
    size_t i = 0, units = 0;
    while (i < n) {
        uint32_t cp = p[i++];
        unsigned extra = 0;
        uint32_t minimum = 0;
        if (cp >= 0xc2 && cp <= 0xdf) { extra = 1; minimum = 0x80; cp &= 0x1f; }
        else if (cp >= 0xe0 && cp <= 0xef) { extra = 2; minimum = 0x800; cp &= 0x0f; }
        else if (cp >= 0xf0 && cp <= 0xf4) { extra = 3; minimum = 0x10000; cp &= 7; }
        else if (cp >= 0x80) return false;
        if (i + extra > n) return false;
        for (unsigned j = 0; j < extra; ++j) {
            unsigned char c = p[i++];
            if ((c & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (c & 0x3f);
        }
        if (cp < minimum || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return false;
        if (cp < 32 || cp == 127 || (cp < 128 && strchr("\\<>:\"|?*", (int)cp))) return false;
        units += cp >= 0x10000 ? 2 : 1;
        if (units > 255) return false;
    }
    return units > 0;
}

static inline bool web_valid_path(const char *path, size_t max_length)
{
    if (!path || path[0] != '/') return false;
    size_t n = strlen(path);
    if (n >= max_length) return false;
    if (n == 1) return true;
    size_t start = 1;
    for (size_t i = 1; i <= n; ++i) {
        if (path[i] != '/' && path[i] != 0) continue;
        size_t len = i - start;
        if (!len || (len == 1 && path[start] == '.') ||
            (len == 2 && path[start] == '.' && path[start + 1] == '.')) return false;
        if (path[i - 1] == '.' || path[i - 1] == ' ') return false;
        if (!web_utf8_component((const unsigned char *)path + start, len)) return false;
        start = i + 1;
    }
    return true;
}

static inline bool web_valid_upload_length(uint64_t length)
{
    return length <= UINT32_MAX;
}

/* Preliminary ESP32-S3 app identity; esp_ota_end performs full image validation. */
static inline bool web_valid_image_prefix(const uint8_t *data, size_t length, const char *project)
{
    /* IDF image header: 24 bytes; first segment header: 8; app descriptor: 256. */
    if (length < 288 || data[0] != 0xe9 || !data[1] || data[1] > 16 ||
        data[12] != 9 || data[13] != 0) return false;
    if (data[32] != 0x32 || data[33] != 0x54 || data[34] != 0xcd || data[35] != 0xab) return false;
    size_t project_len = strlen(project);
    return project_len < 32 && memcmp(data + 80, project, project_len) == 0 && data[80 + project_len] == 0;
}
