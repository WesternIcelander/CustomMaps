#include "json.h"

#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 64

typedef struct {
    Json *j;
    char *p, *end;
    int depth;
} Parser;

static JsonNode *new_node(Parser *ps, JsonType type)
{
    Json *j = ps->j;
    if (j->used >= j->cap) {
        j->error = "too many values";
        return NULL;
    }
    JsonNode *n = &j->nodes[j->used++];
    memset(n, 0, sizeof(*n));
    n->type = type;
    return n;
}

static void skip_ws(Parser *ps)
{
    while (ps->p < ps->end && (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r'))
        ps->p++;
}

static int hex4(const char *s, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v |= (unsigned)(c - 'A' + 10);
        else
            return 0;
    }
    *out = v;
    return 1;
}

static char *put_utf8(char *o, unsigned cp)
{
    if (cp < 0x80) {
        *o++ = (char)cp;
    } else if (cp < 0x800) {
        *o++ = (char)(0xC0 | (cp >> 6));
        *o++ = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        *o++ = (char)(0xE0 | (cp >> 12));
        *o++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *o++ = (char)(0x80 | (cp & 0x3F));
    } else {
        *o++ = (char)(0xF0 | (cp >> 18));
        *o++ = (char)(0x80 | ((cp >> 12) & 0x3F));
        *o++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *o++ = (char)(0x80 | (cp & 0x3F));
    }
    return o;
}

// Decodes the string at ps->p (on the opening quote) in place. Decoded text is never longer than the source.
static char *parse_string(Parser *ps)
{
    char *out = ++ps->p, *o = out;
    while (ps->p < ps->end) {
        char c = *ps->p++;
        if (c == '"') {
            *o = 0;
            return out;
        }
        if (c != '\\') {
            *o++ = c;
            continue;
        }
        if (ps->p >= ps->end)
            break;
        c = *ps->p++;
        switch (c) {
        case '"': case '\\': case '/': *o++ = c; break;
        case 'b': *o++ = '\b'; break;
        case 'f': *o++ = '\f'; break;
        case 'n': *o++ = '\n'; break;
        case 'r': *o++ = '\r'; break;
        case 't': *o++ = '\t'; break;
        case 'u': {
            unsigned cp, lo;
            if (ps->end - ps->p < 4 || !hex4(ps->p, &cp))
                goto bad;
            ps->p += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && ps->end - ps->p >= 6 && ps->p[0] == '\\' && ps->p[1] == 'u' &&
                hex4(ps->p + 2, &lo) && lo >= 0xDC00 && lo < 0xE000) {
                ps->p += 6;
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            o = put_utf8(o, cp);
            break;
        }
        default:
            goto bad;
        }
    }
bad:
    ps->j->error = "bad string";
    return NULL;
}

static JsonNode *parse_value(Parser *ps);

static JsonNode *parse_container(Parser *ps, int is_object)
{
    JsonNode *n = new_node(ps, is_object ? JSON_OBJECT : JSON_ARRAY), *last = NULL;
    if (!n)
        return NULL;
    if (++ps->depth > MAX_DEPTH) {
        ps->j->error = "too deep";
        return NULL;
    }
    char close = is_object ? '}' : ']';
    ps->p++;
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == close) {
        ps->p++;
        ps->depth--;
        return n;
    }
    for (;;) {
        const char *key = NULL;
        skip_ws(ps);
        if (is_object) {
            if (ps->p >= ps->end || *ps->p != '"' || !(key = parse_string(ps))) {
                ps->j->error = "expected a member name";
                return NULL;
            }
            skip_ws(ps);
            if (ps->p >= ps->end || *ps->p != ':') {
                ps->j->error = "expected ':'";
                return NULL;
            }
            ps->p++;
        }
        JsonNode *v = parse_value(ps);
        if (!v)
            return NULL;
        v->key = key;
        if (last)
            last->next = v;
        else
            n->child = v;
        last = v;
        skip_ws(ps);
        if (ps->p < ps->end && *ps->p == ',') {
            ps->p++;
            continue;
        }
        if (ps->p < ps->end && *ps->p == close) {
            ps->p++;
            ps->depth--;
            return n;
        }
        ps->j->error = is_object ? "expected ',' or '}'" : "expected ',' or ']'";
        return NULL;
    }
}

static int match(Parser *ps, const char *word)
{
    size_t n = strlen(word);
    if ((size_t)(ps->end - ps->p) < n || memcmp(ps->p, word, n) != 0)
        return 0;
    ps->p += n;
    return 1;
}

static JsonNode *parse_value(Parser *ps)
{
    skip_ws(ps);
    if (ps->p >= ps->end) {
        ps->j->error = "unexpected end";
        return NULL;
    }
    char c = *ps->p;
    if (c == '{' || c == '[')
        return parse_container(ps, c == '{');
    if (c == '"') {
        JsonNode *n = new_node(ps, JSON_STRING);
        if (n && !(n->str = parse_string(ps)))
            return NULL;
        return n;
    }
    if (c == 't' || c == 'f' || c == 'n') {
        JsonNode *n = new_node(ps, c == 'n' ? JSON_NULL : JSON_BOOL);
        if (n && !match(ps, c == 't' ? "true" : c == 'f' ? "false" : "null")) {
            ps->j->error = "bad literal";
            return NULL;
        }
        if (n)
            n->num = c == 't';
        return n;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        JsonNode *n = new_node(ps, JSON_NUMBER);
        if (!n)
            return NULL;
        char tmp[64];
        size_t k = 0;
        while (ps->p < ps->end && k < sizeof(tmp) - 1 && strchr("+-0123456789.eE", *ps->p))
            tmp[k++] = *ps->p++;
        tmp[k] = 0;
        n->num = strtod(tmp, NULL);
        return n;
    }
    ps->j->error = "unexpected character";
    return NULL;
}

static int count_values(const char *text, size_t len)
{
    size_t n = 1;
    int in_string = 0;
    for (size_t i = 0; i < len; i++) {
        char c = text[i];
        if (in_string) {
            if (c == '\\')
                i++;
            else if (c == '"')
                in_string = 0;
        } else if (c == '"') {
            in_string = 1;
        } else if (c == '[' || c == ',' || c == ':') {
            n++;
        }
    }
    return n > 0x7FFFFFF0 ? 0x7FFFFFF0 : (int)n;
}

JsonNode *json_parse(Json *j, const char *text, size_t len)
{
    memset(j, 0, sizeof(*j));
    if (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) {
        text += 3;
        len -= 3;
    }
    // Nodes needed: every value but the root follows a '[', ',' or ':' outside a string. Counting them first
    // keeps text with long strings (a playlist's base64 cover) from reserving 24 bytes per byte of text.
    j->cap = count_values(text, len);
    j->buf = malloc(len + 1);
    j->nodes = malloc(sizeof(JsonNode) * (size_t)j->cap);
    if (!j->buf || !j->nodes) {
        j->error = "out of memory";
        return NULL;
    }
    memcpy(j->buf, text, len);
    j->buf[len] = 0;
    Parser ps = {j, j->buf, j->buf + len, 0};
    JsonNode *root = parse_value(&ps);
    if (root) {
        skip_ws(&ps);
        if (ps.p != ps.end) {
            j->error = "text after the value";
            return NULL;
        }
    }
    return root;
}

void json_free(Json *j)
{
    free(j->nodes);
    free(j->buf);
    j->nodes = NULL;
    j->buf = NULL;
}

const JsonNode *json_get(const JsonNode *obj, const char *key)
{
    // The last one wins for a repeated name, as in Newtonsoft and JSON.parse.
    const JsonNode *found = NULL;
    if (!obj || obj->type != JSON_OBJECT)
        return NULL;
    for (const JsonNode *c = obj->child; c; c = c->next)
        if (c->key && strcmp(c->key, key) == 0)
            found = c;
    return found;
}

const char *json_get_str(const JsonNode *obj, const char *key)
{
    const JsonNode *n = json_get(obj, key);
    return n && n->type == JSON_STRING ? n->str : NULL;
}
