#ifndef JSON_H
#define JSON_H

#include <stdbool.h>
#include <stddef.h>

/* Extract the string value for a JSON object key, decoding escapes to UTF-8. */
bool json_extract_string(const char *json, const char *key, char *out_val, size_t out_max);

/* Escape a UTF-8 string for safe inclusion inside a JSON string literal (RFC 8259). */
bool json_escape_string(const char *in, char *out, size_t out_max);

#endif /* JSON_H */
