#include "json.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static size_t utf8_char_len(const unsigned char *s)
{
    unsigned char b = s[0];
    if (b < 0x80) return 1;
    if ((b & 0xE0) == 0xC0) {
        if ((s[1] & 0xC0) == 0x80) return 2;
        return 1;
    }
    if ((b & 0xF0) == 0xE0) {
        if ((s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) return 3;
        return 1;
    }
    if ((b & 0xF8) == 0xF0) {
        if ((s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) return 4;
        return 1;
    }
    return 1;
}

bool json_escape_string(const char *in, char *out, size_t out_max)
{
    if (!out || out_max == 0) return false;
    if (!in) {
        out[0] = '\0';
        return true;
    }

    size_t i = 0;
    size_t j = 0;
    bool truncated = false;

    while (in[i] != '\0') {
        unsigned char c = (unsigned char)in[i];
        const char *esc = NULL;

        switch (c) {
            case '"':  esc = "\\\""; break;
            case '\\': esc = "\\\\"; break;
            case '\b': esc = "\\b";  break;
            case '\f': esc = "\\f";  break;
            case '\n': esc = "\\n";  break;
            case '\r': esc = "\\r";  break;
            case '\t': esc = "\\t";  break;
            default: break;
        }

        if (esc) {
            if (j + 2 >= out_max) {
                truncated = true;
                break;
            }
            out[j++] = esc[0];
            out[j++] = esc[1];
            i++;
        } else if (c < 0x20) {
            static const char hex[] = "0123456789abcdef";
            if (j + 6 >= out_max) {
                truncated = true;
                break;
            }
            out[j++] = '\\';
            out[j++] = 'u';
            out[j++] = '0';
            out[j++] = '0';
            out[j++] = hex[(c >> 4) & 0x0F];
            out[j++] = hex[c & 0x0F];
            i++;
        } else {
            size_t clen = utf8_char_len((const unsigned char *)(in + i));
            if (j + clen >= out_max) {
                truncated = true;
                break;
            }
            for (size_t k = 0; k < clen; k++) {
                out[j++] = in[i++];
            }
        }
    }

    out[j] = '\0';
    return !truncated;
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_hex4(const char *p, uint32_t *out)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hex_val(p[i]);
        if (h < 0) return false;
        v = (v << 4) | (uint32_t)h;
    }
    *out = v;
    return true;
}

static size_t encode_utf8(uint32_t cp, char *out, size_t avail)
{
    if (cp <= 0x7F) {
        if (avail < 1) return 0;
        out[0] = (char)cp;
        return 1;
    } else if (cp <= 0x7FF) {
        if (avail < 2) return 0;
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    } else if (cp <= 0xFFFF) {
        if (avail < 3) return 0;
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    } else if (cp <= 0x10FFFF) {
        if (avail < 4) return 0;
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
    return 0;
}

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    return p;
}

/* Advance past a JSON string starting after its opening quote; check exact match with expected_key. */
static const char *scan_json_string_match(const char *p, const char *expected_key, bool *out_matched)
{
    size_t klen = strlen(expected_key);
    size_t ki = 0;
    bool matched = true;

    while (*p != '\0' && *p != '"') {
        unsigned char c = (unsigned char)*p;
        if (c == '\\') {
            p++;
            if (*p == '\0') {
                matched = false;
                break;
            }
            char decoded = *p;
            switch (*p) {
                case '"':  decoded = '"';  break;
                case '\\': decoded = '\\'; break;
                case '/':  decoded = '/';  break;
                case 'b':  decoded = '\b'; break;
                case 'f':  decoded = '\f'; break;
                case 'n':  decoded = '\n'; break;
                case 'r':  decoded = '\r'; break;
                case 't':  decoded = '\t'; break;
                default:
                    matched = false;
                    break;
            }
            if (matched && ki < klen && expected_key[ki] == decoded) {
                ki++;
            } else {
                matched = false;
            }
            p++;
        } else {
            if (matched && ki < klen && expected_key[ki] == *p) {
                ki++;
            } else {
                matched = false;
            }
            p++;
        }
    }

    if (*p != '"') {
        *out_matched = false;
        return p;
    }

    *out_matched = (matched && ki == klen);
    return p + 1;
}

bool json_extract_string(const char *json, const char *key, char *out_val, size_t out_max)
{
    if (!json || !key || !out_val || out_max == 0) return false;
    out_val[0] = '\0';

    const char *p = json;
    while (*p != '\0') {
        if (*p != '"') {
            p++;
            continue;
        }

        bool matched = false;
        p = scan_json_string_match(p + 1, key, &matched);
        if (!matched) continue;

        const char *q = skip_ws(p);
        if (*q != ':') {
            p = q;
            continue;
        }

        q = skip_ws(q + 1);
        if (*q != '"') {
            return false;
        }

        q++; /* skip opening quote of value */
        size_t out_i = 0;
        while (*q != '\0' && *q != '"') {
            if (*q == '\\') {
                q++;
                if (*q == '\0') break;
                if (*q == 'u') {
                    uint32_t cp = 0;
                    if (!parse_hex4(q + 1, &cp)) {
                        /* Malformed \u escape; stop safely */
                        break;
                    }
                    q += 5;
                    /* Decode UTF-16 surrogate pair if present */
                    if (cp >= 0xD800 && cp <= 0xDBFF && q[0] == '\\' && q[1] == 'u') {
                        uint32_t low = 0;
                        if (parse_hex4(q + 2, &low) && low >= 0xDC00 && low <= 0xDFFF) {
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                            q += 6;
                        }
                    }
                    if (cp == 0) break;
                    size_t wrote = encode_utf8(cp, out_val + out_i, (out_max - 1) - out_i);
                    if (wrote == 0) break;
                    out_i += wrote;
                } else {
                    char ch;
                    switch (*q) {
                        case '"':  ch = '"';  break;
                        case '\\': ch = '\\'; break;
                        case '/':  ch = '/';  break;
                        case 'b':  ch = '\b'; break;
                        case 'f':  ch = '\f'; break;
                        case 'n':  ch = '\n'; break;
                        case 'r':  ch = '\r'; break;
                        case 't':  ch = '\t'; break;
                        default:   ch = *q;   break;
                    }
                    q++;
                    if (out_i + 1 >= out_max) break;
                    out_val[out_i++] = ch;
                }
            } else {
                size_t clen = utf8_char_len((const unsigned char *)q);
                if (out_i + clen >= out_max) break;
                for (size_t k = 0; k < clen; k++) {
                    out_val[out_i++] = *q++;
                }
            }
        }

        out_val[out_i] = '\0';
        return out_i > 0;
    }

    return false;
}
