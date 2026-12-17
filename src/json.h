#pragma once
// Small JSON reader for Info.dat: parses a copy of the text into a tree. Used off the game's threads (library scan),
// where the game's own JSON code can't run. Strings are decoded to UTF-8.

#include <stddef.h>

typedef enum { JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } JsonType;

typedef struct JsonNode {
    JsonType type;
    const char *key;  // member name inside an object, else NULL
    const char *str;  // JSON_STRING
    double num;       // JSON_NUMBER, JSON_BOOL (0/1)
    struct JsonNode *child, *next;
} JsonNode;

typedef struct Json {
    JsonNode *nodes;
    int used, cap;
    char *buf;
    const char *error; // set when json_parse fails
} Json;

// Parses `len` bytes of `text` (a leading UTF-8 BOM is skipped). Returns the root, or NULL with j->error set.
// Free with json_free either way.
JsonNode *json_parse(Json *j, const char *text, size_t len);
void json_free(Json *j);

// Member `key` of an object, or NULL.
const JsonNode *json_get(const JsonNode *obj, const char *key);
// String member `key` of an object, or NULL if missing or not a string.
const char *json_get_str(const JsonNode *obj, const char *key);
