#ifndef VORTEK_JSON_LITE_H
#define VORTEK_JSON_LITE_H

#include <stdbool.h>
#include <stddef.h>

/*
 * A tiny JSON reader for flat config files such as a GPU driver's meta.json: it finds one top-level member of an object
 * and returns its value as text. Nested objects/arrays are skipped (they are validated for balance but not returned).
 */

typedef enum JsonKind { JSON_STRING = 1, JSON_NUMBER, JSON_BOOL, JSON_NULL, JSON_OTHER } JsonKind;

typedef struct JsonValue {
    JsonKind kind;
    char text[256];      /* strings are decoded to UTF-8; numbers/bools are the raw token; empty for objects/arrays */
    bool truncated;      /* the value did not fit in `text` */
} JsonValue;

typedef enum JsonStatus {
    JSON_OK = 0,         /* member found */
    JSON_NOT_FOUND,      /* valid object, no such member */
    JSON_ERROR,          /* not a JSON object, or malformed */
} JsonStatus;

extern JsonStatus JsonLite_get(const char* json, const char* key, JsonValue* out);

/* Number from a JSON number or a numeric string ("28"); `fallback` for anything else. */
extern long JsonLite_toLong(const JsonValue* value, long fallback);

#endif
