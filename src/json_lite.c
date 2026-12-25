#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "json_lite.h"

#define MAX_DEPTH 32

typedef struct Cursor { const char* p; } Cursor;

static void skipSpace(Cursor* c) {
    while (*c->p == ' ' || *c->p == '\t' || *c->p == '\n' || *c->p == '\r') c->p++;
}

static int hexValue(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static bool readHex4(Cursor* c, uint32_t* out) {
    uint32_t value = 0;
    for (int i = 0; i < 4; i++) {
        int digit = hexValue(c->p[i]);
        if (digit < 0) return false;
        value = value * 16 + (uint32_t)digit;
    }
    c->p += 4;
    *out = value;
    return true;
}

static void putByte(char* out, size_t outSize, size_t* length, bool* truncated, char byte) {
    if (out && *length + 1 < outSize) out[(*length)++] = byte;
    else if (out) *truncated = true;
}

static void putCodePoint(char* out, size_t outSize, size_t* length, bool* truncated, uint32_t cp) {
    char bytes[4];
    int n;
    if (cp < 0x80) { bytes[0] = (char)cp; n = 1; }
    else if (cp < 0x800) { bytes[0] = (char)(0xC0 | (cp >> 6)); bytes[1] = (char)(0x80 | (cp & 0x3F)); n = 2; }
    else if (cp < 0x10000) { bytes[0] = (char)(0xE0 | (cp >> 12)); bytes[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); bytes[2] = (char)(0x80 | (cp & 0x3F)); n = 3; }
    else { bytes[0] = (char)(0xF0 | (cp >> 18)); bytes[1] = (char)(0x80 | ((cp >> 12) & 0x3F)); bytes[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); bytes[3] = (char)(0x80 | (cp & 0x3F)); n = 4; }

    if (out && *length + (size_t)n < outSize) {
        memcpy(out + *length, bytes, (size_t)n);
        *length += (size_t)n;
    }
    else if (out) *truncated = true;
}

/* Parses a string starting at the opening quote. `out` may be NULL to just skip the string. */
static bool parseString(Cursor* c, char* out, size_t outSize, bool* truncated) {
    if (*c->p != '"') return false;
    c->p++;
    size_t length = 0;

    for (;;) {
        char ch = *c->p;
        if (ch == '\0') return false;                       /* unterminated */
        c->p++;
        if (ch == '"') break;

        if (ch != '\\') {
            putByte(out, outSize, &length, truncated, ch);
            continue;
        }

        char esc = *c->p;
        if (esc == '\0') return false;
        c->p++;
        switch (esc) {
            case '"': case '\\': case '/': putByte(out, outSize, &length, truncated, esc); break;
            case 'b': putByte(out, outSize, &length, truncated, '\b'); break;
            case 'f': putByte(out, outSize, &length, truncated, '\f'); break;
            case 'n': putByte(out, outSize, &length, truncated, '\n'); break;
            case 'r': putByte(out, outSize, &length, truncated, '\r'); break;
            case 't': putByte(out, outSize, &length, truncated, '\t'); break;
            case 'u': {
                uint32_t cp;
                if (!readHex4(c, &cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {         /* high surrogate: needs a \uXXXX low surrogate */
                    uint32_t low;
                    if (c->p[0] != '\\' || c->p[1] != 'u') return false;
                    c->p += 2;
                    if (!readHex4(c, &low) || low < 0xDC00 || low > 0xDFFF) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                }
                else if (cp >= 0xDC00 && cp <= 0xDFFF) return false;   /* lone low surrogate */
                putCodePoint(out, outSize, &length, truncated, cp);
                break;
            }
            default: return false;
        }
    }

    if (out && outSize > 0) out[length] = '\0';
    return true;
}

static bool skipValue(Cursor* c, int depth);

static bool skipContainer(Cursor* c, int depth, char close, bool isObject) {
    if (depth > MAX_DEPTH) return false;
    c->p++;   /* opening bracket */
    skipSpace(c);
    if (*c->p == close) { c->p++; return true; }

    for (;;) {
        skipSpace(c);
        if (isObject) {
            if (!parseString(c, NULL, 0, NULL)) return false;
            skipSpace(c);
            if (*c->p != ':') return false;
            c->p++;
        }
        skipSpace(c);
        if (!skipValue(c, depth + 1)) return false;
        skipSpace(c);
        if (*c->p == ',') { c->p++; continue; }
        if (*c->p == close) { c->p++; return true; }
        return false;
    }
}

static bool skipScalar(Cursor* c) {
    const char* start = c->p;
    while (*c->p && !strchr(",}] \t\r\n", *c->p)) c->p++;
    return c->p > start;
}

static bool skipValue(Cursor* c, int depth) {
    skipSpace(c);
    switch (*c->p) {
        case '"': return parseString(c, NULL, 0, NULL);
        case '{': return skipContainer(c, depth, '}', true);
        case '[': return skipContainer(c, depth, ']', false);
        case '\0': return false;
        default: return skipScalar(c);
    }
}

JsonStatus JsonLite_get(const char* json, const char* key, JsonValue* out) {
    memset(out, 0, sizeof(*out));
    if (!json || !key) return JSON_ERROR;

    Cursor c = {json};
    if ((unsigned char)c.p[0] == 0xEF && (unsigned char)c.p[1] == 0xBB && (unsigned char)c.p[2] == 0xBF) c.p += 3;   /* UTF-8 BOM */
    skipSpace(&c);
    if (*c.p != '{') return JSON_ERROR;
    c.p++;
    skipSpace(&c);
    if (*c.p == '}') return JSON_NOT_FOUND;

    for (;;) {
        skipSpace(&c);
        char name[128];
        bool nameTruncated = false;
        if (!parseString(&c, name, sizeof(name), &nameTruncated)) return JSON_ERROR;
        skipSpace(&c);
        if (*c.p != ':') return JSON_ERROR;
        c.p++;
        skipSpace(&c);

        if (!nameTruncated && strcmp(name, key) == 0) {
            if (*c.p == '"') {
                out->kind = JSON_STRING;
                return parseString(&c, out->text, sizeof(out->text), &out->truncated) ? JSON_OK : JSON_ERROR;
            }
            if (*c.p == '{' || *c.p == '[') {
                out->kind = JSON_OTHER;
                return skipValue(&c, 0) ? JSON_OK : JSON_ERROR;
            }
            const char* start = c.p;
            if (!skipScalar(&c)) return JSON_ERROR;
            size_t length = (size_t)(c.p - start);
            if (length >= sizeof(out->text)) { length = sizeof(out->text) - 1; out->truncated = true; }
            memcpy(out->text, start, length);
            out->text[length] = '\0';
            if (!strcmp(out->text, "true") || !strcmp(out->text, "false")) out->kind = JSON_BOOL;
            else if (!strcmp(out->text, "null")) out->kind = JSON_NULL;
            else if ((out->text[0] >= '0' && out->text[0] <= '9') || out->text[0] == '-') out->kind = JSON_NUMBER;
            else out->kind = JSON_OTHER;
            return JSON_OK;
        }

        if (!skipValue(&c, 0)) return JSON_ERROR;
        skipSpace(&c);
        if (*c.p == ',') { c.p++; continue; }
        if (*c.p == '}') return JSON_NOT_FOUND;
        return JSON_ERROR;
    }
}

long JsonLite_toLong(const JsonValue* value, long fallback) {
    if (!value || (value->kind != JSON_NUMBER && value->kind != JSON_STRING) || value->text[0] == '\0') return fallback;
    char* end = NULL;
    long result = strtol(value->text, &end, 10);
    return (end && *end == '\0') ? result : fallback;
}
