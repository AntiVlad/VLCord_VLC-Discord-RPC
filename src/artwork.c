#include "artwork.h"
#include "json.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winhttp.h>
#endif

/* ─────────────────────────────────────────────────────────────
 * Lifecycle & Locking
 * ───────────────────────────────────────────────────────────── */
static void ctx_lock(artwork_ctx_t *ctx)
{
#ifdef _WIN32
    if (ctx && ctx->cs_initialized) EnterCriticalSection(&ctx->cs);
#else
    (void)ctx;
#endif
}

static void ctx_unlock(artwork_ctx_t *ctx)
{
#ifdef _WIN32
    if (ctx && ctx->cs_initialized) LeaveCriticalSection(&ctx->cs);
#else
    (void)ctx;
#endif
}

void artwork_init(artwork_ctx_t *ctx)
{
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    atomic_init(&ctx->cancelled, false);
#ifdef _WIN32
    InitializeCriticalSection(&ctx->cs);
    ctx->cs_initialized = true;
#endif
}

void artwork_cleanup(artwork_ctx_t *ctx)
{
    if (!ctx) return;
#ifdef _WIN32
    if (ctx->cs_initialized) {
        DeleteCriticalSection(&ctx->cs);
        ctx->cs_initialized = false;
    }
#endif
}

void artwork_cancel(artwork_ctx_t *ctx)
{
    if (!ctx) return;
    atomic_store(&ctx->cancelled, true);
}

static bool is_cancelled(const artwork_ctx_t *ctx)
{
    return ctx && atomic_load(&ctx->cancelled);
}

static uint64_t get_monotonic_ms(void)
{
#ifdef _WIN32
    return GetTickCount64();
#else
    return 0;
#endif
}

/* ─────────────────────────────────────────────────────────────
 * Portable String & Encoding Utilities
 * ───────────────────────────────────────────────────────────── */
static bool has_text(const char *s)
{
    return s && s[0] != '\0';
}

static int ascii_strcasecmp(const char *a, const char *b)
{
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static bool has_ext_in_list(const char *path, const char *const *exts)
{
    if (!has_text(path)) return false;

    char buf[512];
    size_t len = strlen(path);
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    memcpy(buf, path, len);
    buf[len] = '\0';

    /* Strip URI query/fragment before checking extension */
    char *q = strpbrk(buf, "?#");
    if (q) *q = '\0';

    const char *dot = strrchr(buf, '.');
    if (!dot) return false;

    for (size_t k = 0; exts[k]; k++) {
        if (ascii_strcasecmp(dot, exts[k]) == 0) return true;
    }
    return false;
}

static bool is_audio_path(const char *path)
{
    static const char *const audio_exts[] = {
        ".mp3", ".flac", ".ogg", ".opus", ".wav", ".m4a",
        ".aac", ".wma", ".aiff", ".alac", ".ape", ".wv", NULL
    };
    return has_ext_in_list(path, audio_exts);
}

static bool is_video_path(const char *path)
{
    static const char *const video_exts[] = {
        ".mkv", ".mp4", ".m4v", ".avi", ".webm", ".mov",
        ".wmv", ".flv", ".ts", ".m2ts", ".mpg", ".mpeg", ".ogv", NULL
    };
    return has_ext_in_list(path, video_exts);
}

static void strip_known_media_ext(char *buf)
{
    if (is_video_path(buf) || is_audio_path(buf)) {
        char *dot = strrchr(buf, '.');
        if (dot) *dot = '\0';
    }
}

bool artwork_url_encode(const char *in, char *out, size_t out_max)
{
    if (!out || out_max == 0) return false;
    if (!in) {
        out[0] = '\0';
        return true;
    }

    static const char hex[] = "0123456789ABCDEF";
    size_t j = 0;
    bool truncated = false;

    for (size_t i = 0; in[i] != '\0'; i++) {
        unsigned char c = (unsigned char)in[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            if (j + 1 >= out_max) {
                truncated = true;
                break;
            }
            out[j++] = (char)c;
        } else {
            if (j + 3 >= out_max) {
                truncated = true;
                break;
            }
            out[j++] = '%';
            out[j++] = hex[(c >> 4) & 0x0F];
            out[j++] = hex[c & 0x0F];
        }
    }

    out[j] = '\0';
    return !truncated;
}

/* ─────────────────────────────────────────────────────────────
 * Parsing & Filename Cleaning
 * ───────────────────────────────────────────────────────────── */
static bool is_year(const char *str)
{
    if (!str || strlen(str) != 4) return false;
    for (int i = 0; i < 4; i++) {
        if (!isdigit((unsigned char)str[i])) return false;
    }
    int y = atoi(str);
    return (y >= 1900 && y <= 2099);
}

static bool is_anime_uploader(const char *tag)
{
    static const char *const list[] = {
        "anidl", "subsplease", "horriblesubs", "erai-raws", "erai", "judas",
        "nyaa", "commie", "coalgirls", "vivid", "golumpa", "animetime",
        "animetosho", "sakurato", "attkc", "ember", NULL
    };
    char lower[64];
    size_t i = 0;
    for (; tag[i] && i + 1 < sizeof(lower); i++) {
        lower[i] = (char)tolower((unsigned char)tag[i]);
    }
    lower[i] = '\0';

    for (int k = 0; list[k]; k++) {
        if (strstr(lower, list[k])) return true;
    }
    return false;
}

static bool is_noise_keyword(const char *str)
{
    static const char *const tags[] = {
        "1080p", "720p", "480p", "2160p", "4k", "hdr", "hdr10", "dv",
        "web-dl", "webrip", "web", "bluray", "bdrip", "dvdrip", "hdrip",
        "x264", "x265", "hevc", "h264", "av1", "10bit", "aac", "dts",
        "ddp5", "5.1", "6ch", "repack", "proper", "yts", "pahe", "remux", NULL
    };
    char lower[64];
    size_t i = 0;
    for (; str[i] && i + 1 < sizeof(lower) && !isspace((unsigned char)str[i]); i++) {
        lower[i] = (char)tolower((unsigned char)str[i]);
    }
    lower[i] = '\0';

    for (int k = 0; tags[k]; k++) {
        if (strcmp(lower, tags[k]) == 0) return true;
    }
    return false;
}

static int parse_digits_max(const char *p, int max_digits, int *digits_read)
{
    int val = 0;
    int count = 0;
    while (count < max_digits && isdigit((unsigned char)p[count])) {
        val = val * 10 + (p[count] - '0');
        count++;
    }
    if (digits_read) *digits_read = count;
    return val;
}

static bool match_tv_marker(const char *buf, const char *sp, int *season, int *episode)
{
    if (sp > buf && sp[-1] != ' ' && sp[-1] != '-' && sp[-1] != '_' && sp[-1] != '.') {
        return false;
    }

    /* Pattern 1: SxxExx (1-2 digit season, 1-3 digit episode) */
    if (sp[0] == 'S' || sp[0] == 's') {
        int sd = 0;
        int s = parse_digits_max(sp + 1, 2, &sd);
        if (sd >= 1 && (sp[1 + sd] == 'E' || sp[1 + sd] == 'e')) {
            int ed = 0;
            int e = parse_digits_max(sp + 2 + sd, 3, &ed);
            char after = sp[2 + sd + ed];
            if (ed >= 1 && !isalnum((unsigned char)after)) {
                *season = s;
                *episode = e;
                return true;
            }
        }
    }

    /* Pattern 2: 1x02 (1-2 digit season + x/X + 2-3 digit episode) */
    if (isdigit((unsigned char)sp[0])) {
        int sd = 0;
        int s = parse_digits_max(sp, 2, &sd);
        if (sd >= 1 && (sp[sd] == 'x' || sp[sd] == 'X')) {
            int ed = 0;
            int e = parse_digits_max(sp + sd + 1, 3, &ed);
            char after = sp[sd + 1 + ed];
            if (ed >= 2 && !isalnum((unsigned char)after)) {
                *season = s;
                *episode = e;
                return true;
            }
        }
    }

    return false;
}

static void basename_from_path(const char *in, char *out, size_t out_max)
{
    const char *fwd = strrchr(in, '/');
    const char *back = strrchr(in, '\\');
    const char *sep = (fwd && back) ? (fwd > back ? fwd : back) : (fwd ? fwd : back);
    const char *base = sep ? sep + 1 : in;

    size_t len = strlen(base);
    if (len >= out_max) len = out_max - 1;
    memcpy(out, base, len);
    out[len] = '\0';
}

void artwork_parse_filename(const char *in, char *out_title, size_t title_max,
                            int *out_year, int *out_season, int *out_episode,
                            bool *out_is_anime, bool *out_is_tv)
{
    if (!out_title || title_max == 0) return;
    out_title[0] = '\0';
    if (out_year) *out_year = 0;
    if (out_season) *out_season = 0;
    if (out_episode) *out_episode = 0;
    if (out_is_anime) *out_is_anime = false;
    if (out_is_tv) *out_is_tv = false;
    if (!in || in[0] == '\0') return;

    /* 1. Strip directory path taking rightmost separator */
    char buf[512];
    basename_from_path(in, buf, sizeof(buf));

    /* 2. Strip known media extension */
    strip_known_media_ext(buf);

    /* 3. Strip leading uploader bracket e.g. [AniDL] or [SubsPlease] */
    const char *start = buf;
    while (*start == ' ' || *start == '\t') start++;
    if (*start == '[' || *start == '(') {
        char close_ch = (*start == '[') ? ']' : ')';
        const char *close_b = strchr(start + 1, close_ch);
        if (close_b) {
            char tag[64];
            size_t tlen = (size_t)(close_b - (start + 1));
            if (tlen >= sizeof(tag)) tlen = sizeof(tag) - 1;
            memcpy(tag, start + 1, tlen);
            tag[tlen] = '\0';

            const char *after = close_b + 1;
            while (*after == ' ' || *after == '\t' || *after == '-' || *after == '_') after++;

            if (after[0] != '\0' && !is_year(tag)) {
                if (is_anime_uploader(tag) && out_is_anime) *out_is_anime = true;
                start = after;
            }
        }
    }

    /* 4. Extract bracketed (YYYY) / [YYYY] and strip matched inline brackets */
    char clean_buf[512];
    size_t cb_len = 0;
    int parsed_year = 0;
    for (size_t i = 0; start[i] != '\0' && cb_len + 1 < sizeof(clean_buf); i++) {
        char c = start[i];
        if (c == '[' || c == '(') {
            char close_ch = (c == '[') ? ']' : ')';
            const char *close_b = strchr(start + i + 1, close_ch);
            if (close_b) {
                size_t inner_len = (size_t)(close_b - (start + i + 1));
                if (inner_len == 4 && parsed_year == 0) {
                    char ybuf[5];
                    memcpy(ybuf, start + i + 1, 4);
                    ybuf[4] = '\0';
                    if (is_year(ybuf)) parsed_year = atoi(ybuf);
                }
                i = (size_t)(close_b - start);
                continue;
            }
        }
        clean_buf[cb_len++] = c;
    }
    clean_buf[cb_len] = '\0';

    /* Replace dots and underscores with space */
    for (size_t i = 0; i < cb_len; i++) {
        if (clean_buf[i] == '.' || clean_buf[i] == '_') clean_buf[i] = ' ';
    }

    /* Check SxxExx or 1x02 pattern */
    for (char *sp = clean_buf; *sp; sp++) {
        int s = 0;
        int e = 0;
        if (match_tv_marker(clean_buf, sp, &s, &e)) {
            if (out_season) *out_season = s;
            if (out_episode) *out_episode = e;
            if (out_is_tv) *out_is_tv = true;
            *sp = '\0';
            break;
        }
    }

    /* Check " - 01" anime episode dash (ignore release years >= 1900) */
    char *ep_dash = strstr(clean_buf, " - ");
    if (ep_dash) {
        const char *after = ep_dash + 3;
        if (isdigit((unsigned char)*after)) {
            int digits = 0;
            int ep = parse_digits_max(after, 4, &digits);
            if (digits > 0 && ep > 0 && ep < 1900) {
                *ep_dash = '\0';
                if (out_episode && *out_episode == 0) *out_episode = ep;
                if (out_is_anime) *out_is_anime = true;
            }
        }
    }

    /* 5. Tokenize words without strtok, stop at quality noise or trailing year */
    size_t out_len = 0;
    const char *cursor = clean_buf;
    while (*cursor != '\0') {
        while (*cursor == ' ' || *cursor == '\t') cursor++;
        if (*cursor == '\0') break;

        const char *tok_start = cursor;
        while (*cursor != '\0' && *cursor != ' ' && *cursor != '\t') cursor++;
        size_t tlen = (size_t)(cursor - tok_start);

        char tok[128];
        size_t copy_len = (tlen < sizeof(tok) - 1) ? tlen : sizeof(tok) - 1;
        memcpy(tok, tok_start, copy_len);
        tok[copy_len] = '\0';

        if (out_len > 0 && is_year(tok)) {
            if (parsed_year == 0) parsed_year = atoi(tok);
            break;
        }
        if (is_noise_keyword(tok)) break;

        size_t need = (out_len > 0 ? 1 : 0) + tlen;
        if (out_len + need + 1 <= title_max) {
            if (out_len > 0) out_title[out_len++] = ' ';
            memcpy(out_title + out_len, tok_start, tlen);
            out_len += tlen;
        } else {
            break;
        }
    }
    out_title[out_len] = '\0';

    if (out_year) *out_year = parsed_year;
}

/* ─────────────────────────────────────────────────────────────
 * Detection Entry Point
 * ───────────────────────────────────────────────────────────── */
void artwork_detect_media(const media_meta_input_t *meta, media_info_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!meta) return;

    const char *raw_name = has_text(meta->filename)
                           ? meta->filename
                           : (has_text(meta->title) ? meta->title
                              : (has_text(meta->uri) ? meta->uri : ""));

    bool audio_by_ext = is_audio_path(meta->filename) || is_audio_path(meta->uri);
    bool audio_by_tags = has_text(meta->artist) && has_text(meta->album);
    bool audio_by_es = meta->has_audio_es && !meta->has_video_es;
    bool audio_by_stream = has_text(meta->now_playing) && !meta->has_video_es;

    /* 1. Music / Audio */
    if (audio_by_ext || audio_by_tags || audio_by_es || audio_by_stream) {
        out->type = MEDIA_TYPE_MUSIC;
        if (has_text(meta->artist)) {
            snprintf(out->artist, sizeof(out->artist), "%s", meta->artist);
        }
        if (has_text(meta->album)) {
            snprintf(out->album, sizeof(out->album), "%s", meta->album);
        }

        artwork_parse_filename(raw_name, out->clean_name, sizeof(out->clean_name),
                               &out->year, NULL, NULL, NULL, NULL);

        const char *track_title = has_text(meta->now_playing) ? meta->now_playing
                                : (has_text(meta->title) && !is_audio_path(meta->title) ? meta->title
                                   : (has_text(out->clean_name) ? out->clean_name : "Audio Track"));
        snprintf(out->title, sizeof(out->title), "%s", track_title);
        return;
    }

    /* 2. Native VLC TV Show metadata */
    if (has_text(meta->show_name) || (has_text(meta->season) && has_text(meta->episode))) {
        out->type = MEDIA_TYPE_TV_SHOW;
        artwork_parse_filename(raw_name, out->clean_name, sizeof(out->clean_name),
                               &out->year, &out->season, &out->episode, NULL, NULL);
        if (has_text(meta->season)) out->season = atoi(meta->season);
        if (has_text(meta->episode)) out->episode = atoi(meta->episode);

        const char *show = has_text(meta->show_name) ? meta->show_name : out->clean_name;
        snprintf(out->show_name, sizeof(out->show_name), "%s", show);

        if (out->season > 0 || out->episode > 0) {
            snprintf(out->title, sizeof(out->title), "S%02dE%02d", out->season, out->episode);
        } else if (has_text(meta->title)) {
            snprintf(out->title, sizeof(out->title), "%s", meta->title);
        } else {
            snprintf(out->title, sizeof(out->title), "%s", out->show_name);
        }
        return;
    }

    /* 3. Filename & Title heuristics */
    bool is_anime_hint = false;
    bool is_tv_hint = false;
    artwork_parse_filename(raw_name, out->clean_name, sizeof(out->clean_name),
                           &out->year, &out->season, &out->episode,
                           &is_anime_hint, &is_tv_hint);

    if (is_anime_hint) {
        out->type = MEDIA_TYPE_ANIME;
        snprintf(out->show_name, sizeof(out->show_name), "%s", out->clean_name);
        snprintf(out->title, sizeof(out->title), "%s", out->clean_name);
        return;
    }

    if (is_tv_hint || out->season > 0) {
        out->type = MEDIA_TYPE_TV_SHOW;
        snprintf(out->show_name, sizeof(out->show_name), "%s", out->clean_name);
        snprintf(out->title, sizeof(out->title), "S%02dE%02d", out->season, out->episode);
        return;
    }

    /* 4. Movie / Video Default */
    out->type = MEDIA_TYPE_MOVIE;
    if (has_text(meta->title) && !is_video_path(meta->title)) {
        snprintf(out->title, sizeof(out->title), "%s", meta->title);
    } else if (has_text(out->clean_name)) {
        snprintf(out->title, sizeof(out->title), "%s", out->clean_name);
    } else if (has_text(raw_name)) {
        char base[256];
        basename_from_path(raw_name, base, sizeof(base));
        strip_known_media_ext(base);
        snprintf(out->title, sizeof(out->title), "%s", base);
    }
}

/* ─────────────────────────────────────────────────────────────
 * Cache (Positive + Negative TTL, Deterministic Oldest Eviction)
 * ───────────────────────────────────────────────────────────── */
bool artwork_cache_get(artwork_ctx_t *ctx, const char *key, uint64_t now_ms,
                       char *out_url, size_t out_max, bool *out_found)
{
    if (!ctx || !key || !out_url || out_max == 0 || !out_found) return false;
    out_url[0] = '\0';
    *out_found = false;

    ctx_lock(ctx);
    for (int i = 0; i < ARTWORK_CACHE_SIZE; i++) {
        artwork_cache_entry_t *e = &ctx->cache[i];
        if (!e->valid || strcmp(e->key, key) != 0) continue;

        uint64_t ttl = e->found ? ARTWORK_CACHE_POS_TTL_MS : ARTWORK_CACHE_NEG_TTL_MS;
        if (now_ms >= e->timestamp_ms && (now_ms - e->timestamp_ms) < ttl) {
            snprintf(out_url, out_max, "%s", e->url);
            *out_found = e->found;
            ctx_unlock(ctx);
            return true;
        }
        e->valid = false;
        break;
    }
    ctx_unlock(ctx);
    return false;
}

void artwork_cache_put(artwork_ctx_t *ctx, const char *key, const char *url,
                       bool found, uint64_t now_ms)
{
    if (!ctx || !key) return;

    ctx_lock(ctx);
    int target = -1;
    int oldest = 0;

    for (int i = 0; i < ARTWORK_CACHE_SIZE; i++) {
        artwork_cache_entry_t *e = &ctx->cache[i];
        if (e->valid && strcmp(e->key, key) == 0) {
            target = i;
            break;
        }
        if (!e->valid && target < 0) {
            target = i;
        }
        if (e->valid && e->timestamp_ms < ctx->cache[oldest].timestamp_ms) {
            oldest = i;
        }
    }

    if (target < 0) target = oldest;

    artwork_cache_entry_t *slot = &ctx->cache[target];
    snprintf(slot->key, sizeof(slot->key), "%s", key);
    snprintf(slot->url, sizeof(slot->url), "%s", (found && url) ? url : "");
    slot->timestamp_ms = now_ms;
    slot->valid = true;
    slot->found = found;
    ctx_unlock(ctx);
}

/* ─────────────────────────────────────────────────────────────
 * HTTP Request Engine & Artwork Providers (Windows WinHTTP)
 * ───────────────────────────────────────────────────────────── */
#ifdef _WIN32

static bool utf8_to_wide(const char *src, wchar_t *dst, size_t dst_count)
{
    if (!dst || dst_count == 0) return false;
    if (!src) {
        dst[0] = L'\0';
        return true;
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, (int)dst_count);
    dst[dst_count - 1] = L'\0';
    return n > 0;
}

static bool http_request(artwork_ctx_t *ctx, const char *host, const char *path,
                         const char *method, const char *headers_extra,
                         const char *post_data, char *out_buf, size_t out_max,
                         int *out_status)
{
    if (out_status) *out_status = 0;
    if (out_buf && out_max > 0) out_buf[0] = '\0';
    if (is_cancelled(ctx) || !host || !path) return false;

    wchar_t w_host[256];
    wchar_t w_path[1024];
    wchar_t w_verb[16];
    if (!utf8_to_wide(host, w_host, 256) ||
        !utf8_to_wide(path, w_path, 1024) ||
        !utf8_to_wide(method ? method : "GET", w_verb, 16)) {
        return false;
    }

    HINTERNET hSession = WinHttpOpen(L"VLCord/1.0 (https://github.com/AntiVlad/VLCord_VLC-Discord-RPC)",
                                     WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;

    WinHttpSetTimeouts(hSession, 2000, 3000, 3000, 4000);

    HINTERNET hConnect = WinHttpConnect(hSession, w_host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, w_verb, w_path, NULL,
                                            WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    wchar_t headers[2048];
    headers[0] = L'\0';
    if (post_data) {
        wcsncat(headers, L"Content-Type: application/json\r\n", 2048 - wcslen(headers) - 1);
    }
    if (headers_extra) {
        wchar_t w_extra[1536];
        if (!utf8_to_wide(headers_extra, w_extra, 1536)) {
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return false;
        }
        wcsncat(headers, w_extra, 2048 - wcslen(headers) - 1);
    }

    DWORD hdr_len = (DWORD)wcslen(headers);
    DWORD body_len = post_data ? (DWORD)strlen(post_data) : 0;

    BOOL res = WinHttpSendRequest(hRequest,
                                  hdr_len > 0 ? headers : WINHTTP_NO_ADDITIONAL_HEADERS,
                                  hdr_len,
                                  post_data ? (LPVOID)post_data : WINHTTP_NO_REQUEST_DATA,
                                  body_len, body_len, 0);
    if (res) res = WinHttpReceiveResponse(hRequest, NULL);

    DWORD status_code = 0;
    if (res) {
        DWORD sc_size = sizeof(status_code);
        if (!WinHttpQueryHeaders(hRequest,
                                 WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX,
                                 &status_code, &sc_size, WINHTTP_NO_HEADER_INDEX)) {
            status_code = 0;
        }
        if (out_status) *out_status = (int)status_code;
    }

    bool ok = res && (status_code >= 200 && status_code < 300);

    if (ok && out_buf && out_max > 0) {
        size_t total_read = 0;
        while (!is_cancelled(ctx) && total_read + 1 < out_max) {
            DWORD avail = (DWORD)((out_max - 1) - total_read);
            DWORD to_read = avail < 4096 ? avail : 4096;
            DWORD bytes_read = 0;
            if (!WinHttpReadData(hRequest, out_buf + total_read, to_read, &bytes_read) || bytes_read == 0) {
                break;
            }
            total_read += bytes_read;
        }
        out_buf[total_read] = '\0';
        ok = !is_cancelled(ctx) && total_read > 0;
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

/* Provider 1: AniList GraphQL API (Anime) */
static bool fetch_anilist_artwork(artwork_ctx_t *ctx, const char *query, char *out_url, size_t out_max)
{
    if (!has_text(query) || is_cancelled(ctx)) return false;

    char safe_query[512];
    json_escape_string(query, safe_query, sizeof(safe_query));

    char json_body[1024];
    int blen = snprintf(json_body, sizeof(json_body),
                        "{\"query\":\"query($search:String){Media(search:$search,type:ANIME)"
                        "{coverImage{extraLarge large}}}\",\"variables\":{\"search\":\"%s\"}}",
                        safe_query);
    if (blen < 0 || (size_t)blen >= sizeof(json_body)) return false;

    char resp[16384];
    if (!http_request(ctx, "graphql.anilist.co", "/", "POST", NULL, json_body, resp, sizeof(resp), NULL)) {
        return false;
    }

    return json_extract_string(resp, "extraLarge", out_url, out_max) ||
           json_extract_string(resp, "large", out_url, out_max);
}

/* Provider 2: OMDb API (Optional user key) */
static bool omdb_try_query(artwork_ctx_t *ctx, const char *enc_query, const char *enc_key,
                           char mode, int year, char *out_url, size_t out_max)
{
    char path[768];
    int plen;
    if (year > 0) {
        plen = snprintf(path, sizeof(path), "/?%c=%s&y=%d&apikey=%s", mode, enc_query, year, enc_key);
    } else {
        plen = snprintf(path, sizeof(path), "/?%c=%s&apikey=%s", mode, enc_query, enc_key);
    }
    if (plen < 0 || (size_t)plen >= sizeof(path)) return false;

    char resp[16384];
    if (!http_request(ctx, "www.omdbapi.com", path, "GET", NULL, NULL, resp, sizeof(resp), NULL)) {
        return false;
    }

    char poster[512];
    if (json_extract_string(resp, "Poster", poster, sizeof(poster)) && strcmp(poster, "N/A") != 0) {
        snprintf(out_url, out_max, "%s", poster);
        return true;
    }
    return false;
}

static bool fetch_omdb_artwork(artwork_ctx_t *ctx, const char *query, int year,
                               const char *api_key, char *out_url, size_t out_max)
{
    if (!has_text(query) || !has_text(api_key) || is_cancelled(ctx)) return false;

    char enc_query[512];
    char enc_key[256];
    if (!artwork_url_encode(query, enc_query, sizeof(enc_query)) ||
        !artwork_url_encode(api_key, enc_key, sizeof(enc_key))) {
        return false;
    }

    if (year > 0 && omdb_try_query(ctx, enc_query, enc_key, 's', year, out_url, out_max)) return true;
    if (omdb_try_query(ctx, enc_query, enc_key, 's', 0, out_url, out_max)) return true;
    if (year > 0 && omdb_try_query(ctx, enc_query, enc_key, 't', year, out_url, out_max)) return true;
    return omdb_try_query(ctx, enc_query, enc_key, 't', 0, out_url, out_max);
}

/* Provider 3: TVmaze API */
static bool fetch_tvmaze_artwork(artwork_ctx_t *ctx, const char *query, char *out_url, size_t out_max)
{
    if (!has_text(query) || is_cancelled(ctx)) return false;

    char enc[512];
    if (!artwork_url_encode(query, enc, sizeof(enc))) return false;

    char path[768];
    int plen = snprintf(path, sizeof(path), "/singlesearch/shows?q=%s", enc);
    if (plen < 0 || (size_t)plen >= sizeof(path)) return false;

    char resp[16384];
    if (!http_request(ctx, "api.tvmaze.com", path, "GET", NULL, NULL, resp, sizeof(resp), NULL)) {
        return false;
    }

    const char *img_block = strstr(resp, "\"image\"");
    if (img_block) {
        return json_extract_string(img_block, "original", out_url, out_max) ||
               json_extract_string(img_block, "medium", out_url, out_max);
    }
    return false;
}

/* Provider 4: iTunes Store API */
static bool fetch_itunes_artwork(artwork_ctx_t *ctx, const char *query, const char *entity,
                                 char *out_url, size_t out_max)
{
    if (!has_text(query) || is_cancelled(ctx)) return false;

    char enc[512];
    if (!artwork_url_encode(query, enc, sizeof(enc))) return false;

    char path[768];
    int plen;
    if (has_text(entity)) {
        char enc_entity[64];
        if (!artwork_url_encode(entity, enc_entity, sizeof(enc_entity))) return false;
        plen = snprintf(path, sizeof(path), "/search?term=%s&entity=%s&limit=1", enc, enc_entity);
    } else {
        plen = snprintf(path, sizeof(path), "/search?term=%s&limit=1", enc);
    }
    if (plen < 0 || (size_t)plen >= sizeof(path)) return false;

    char resp[16384];
    if (!http_request(ctx, "itunes.apple.com", path, "GET", NULL, NULL, resp, sizeof(resp), NULL)) {
        return false;
    }

    char img[512];
    if (json_extract_string(resp, "artworkUrl100", img, sizeof(img)) ||
        json_extract_string(resp, "artworkUrl60", img, sizeof(img)) ||
        json_extract_string(resp, "artworkUrl30", img, sizeof(img))) {
        char *p = strstr(img, "100x100bb");
        if (!p) p = strstr(img, "60x60bb");
        if (!p) p = strstr(img, "30x30bb");
        if (p) {
            size_t prefix_len = (size_t)(p - img);
            snprintf(out_url, out_max, "%.*s1000x1000bb.jpg", (int)prefix_len, img);
        } else {
            snprintf(out_url, out_max, "%s", img);
        }
        return true;
    }
    return false;
}

/* Provider 5: MusicBrainz + Cover Art Archive (verified via HEAD) */
static bool fetch_musicbrainz_artwork(artwork_ctx_t *ctx, const char *artist, const char *album,
                                      char *out_url, size_t out_max)
{
    if (!has_text(artist) || !has_text(album) || is_cancelled(ctx)) return false;

    char enc_artist[512];
    char enc_album[512];
    if (!artwork_url_encode(artist, enc_artist, sizeof(enc_artist)) ||
        !artwork_url_encode(album, enc_album, sizeof(enc_album))) {
        return false;
    }

    char path[1024];
    int plen = snprintf(path, sizeof(path),
                        "/ws/2/release/?query=artist:%%22%s%%22%%20AND%%20release:%%22%s%%22&fmt=json&limit=1",
                        enc_artist, enc_album);
    if (plen < 0 || (size_t)plen >= sizeof(path)) return false;

    char resp[16384];
    if (!http_request(ctx, "musicbrainz.org", path, "GET", NULL, NULL, resp, sizeof(resp), NULL)) {
        return false;
    }

    char mbid[128];
    if (!json_extract_string(resp, "id", mbid, sizeof(mbid))) return false;

    /* Validate MBID chars before constructing path */
    for (size_t i = 0; mbid[i] != '\0'; i++) {
        if (!isalnum((unsigned char)mbid[i]) && mbid[i] != '-') return false;
    }

    char caa_path[256];
    int clen = snprintf(caa_path, sizeof(caa_path), "/release/%s/front-500", mbid);
    if (clen < 0 || (size_t)clen >= sizeof(caa_path)) return false;

    if (http_request(ctx, "coverartarchive.org", caa_path, "HEAD", NULL, NULL, NULL, 0, NULL)) {
        snprintf(out_url, out_max, "https://coverartarchive.org%s", caa_path);
        return true;
    }
    return false;
}

/* Provider 6: TVDB API (Optional user key, thread-safe token cache) */
static bool is_safe_header_token(const char *s)
{
    if (!has_text(s)) return false;
    for (size_t i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x21 || c == 0x7F) return false;
    }
    return true;
}

static bool tvdb_get_token(artwork_ctx_t *ctx, const char *api_key, char *out_token, size_t out_max)
{
    if (!ctx || !has_text(api_key) || !out_token || out_max == 0) return false;

    uint64_t now = get_monotonic_ms();
    ctx_lock(ctx);
    if (ctx->tvdb_token[0] != '\0' && (now - ctx->tvdb_token_time_ms) < ARTWORK_CACHE_POS_TTL_MS) {
        snprintf(out_token, out_max, "%s", ctx->tvdb_token);
        ctx_unlock(ctx);
        return true;
    }
    ctx_unlock(ctx);

    char safe_key[256];
    if (!json_escape_string(api_key, safe_key, sizeof(safe_key))) return false;

    char body[384];
    int blen = snprintf(body, sizeof(body), "{\"apikey\":\"%s\"}", safe_key);
    if (blen < 0 || (size_t)blen >= sizeof(body)) return false;

    char resp[4096];
    if (!http_request(ctx, "api4.thetvdb.com", "/v4/login", "POST", NULL, body, resp, sizeof(resp), NULL)) {
        return false;
    }

    char token[1024];
    if (!json_extract_string(resp, "token", token, sizeof(token)) || !is_safe_header_token(token)) {
        return false;
    }

    ctx_lock(ctx);
    snprintf(ctx->tvdb_token, sizeof(ctx->tvdb_token), "%s", token);
    ctx->tvdb_token_time_ms = get_monotonic_ms();
    snprintf(out_token, out_max, "%s", ctx->tvdb_token);
    ctx_unlock(ctx);
    return true;
}

static void tvdb_invalidate_token(artwork_ctx_t *ctx)
{
    if (!ctx) return;
    ctx_lock(ctx);
    ctx->tvdb_token[0] = '\0';
    ctx->tvdb_token_time_ms = 0;
    ctx_unlock(ctx);
}

static bool fetch_tvdb_artwork(artwork_ctx_t *ctx, const char *query, const char *type_str,
                               const char *api_key, char *out_url, size_t out_max)
{
    if (!has_text(query) || !has_text(api_key) || is_cancelled(ctx)) return false;

    char token[1024];
    if (!tvdb_get_token(ctx, api_key, token, sizeof(token))) return false;

    char enc_query[512];
    if (!artwork_url_encode(query, enc_query, sizeof(enc_query))) return false;

    char path[768];
    int plen = snprintf(path, sizeof(path), "/v4/search?query=%s&type=%s", enc_query, type_str);
    if (plen < 0 || (size_t)plen >= sizeof(path)) return false;

    char auth_header[1200];
    snprintf(auth_header, sizeof(auth_header), "Authorization: Bearer %s\r\n", token);

    char resp[16384];
    int status = 0;
    if (!http_request(ctx, "api4.thetvdb.com", path, "GET", auth_header, NULL, resp, sizeof(resp), &status)) {
        if (status == 401) {
            tvdb_invalidate_token(ctx);
        }
        return false;
    }

    return json_extract_string(resp, "image_url", out_url, out_max) ||
           json_extract_string(resp, "image", out_url, out_max);
}

#else /* !_WIN32 */

static bool fetch_anilist_artwork(artwork_ctx_t *ctx, const char *query, char *out_url, size_t out_max)
{
    (void)ctx; (void)query; (void)out_url; (void)out_max;
    return false;
}
static bool fetch_omdb_artwork(artwork_ctx_t *ctx, const char *query, int year,
                               const char *api_key, char *out_url, size_t out_max)
{
    (void)ctx; (void)query; (void)year; (void)api_key; (void)out_url; (void)out_max;
    return false;
}
static bool fetch_tvmaze_artwork(artwork_ctx_t *ctx, const char *query, char *out_url, size_t out_max)
{
    (void)ctx; (void)query; (void)out_url; (void)out_max;
    return false;
}
static bool fetch_itunes_artwork(artwork_ctx_t *ctx, const char *query, const char *entity,
                                 char *out_url, size_t out_max)
{
    (void)ctx; (void)query; (void)entity; (void)out_url; (void)out_max;
    return false;
}
static bool fetch_musicbrainz_artwork(artwork_ctx_t *ctx, const char *artist, const char *album,
                                      char *out_url, size_t out_max)
{
    (void)ctx; (void)artist; (void)album; (void)out_url; (void)out_max;
    return false;
}
static bool fetch_tvdb_artwork(artwork_ctx_t *ctx, const char *query, const char *type_str,
                               const char *api_key, char *out_url, size_t out_max)
{
    (void)ctx; (void)query; (void)type_str; (void)api_key; (void)out_url; (void)out_max;
    return false;
}

#endif /* _WIN32 */

/* ─────────────────────────────────────────────────────────────
 * Artwork Resolution Entry Point
 * ───────────────────────────────────────────────────────────── */
bool artwork_get_url(artwork_ctx_t *ctx, const media_info_t *info,
                     const char *tvdb_api_key, const char *omdb_api_key,
                     char *out_url, size_t out_max)
{
    if (!ctx || !info || !out_url || out_max == 0) return false;
    out_url[0] = '\0';
    if (is_cancelled(ctx)) return false;

    char cache_key[256];
    switch (info->type) {
        case MEDIA_TYPE_MUSIC:
            snprintf(cache_key, sizeof(cache_key), "music:%.80s-%.80s-%.80s",
                     info->artist, info->album, info->title);
            break;
        case MEDIA_TYPE_TV_SHOW:
            snprintf(cache_key, sizeof(cache_key), "tv:%.200s", info->show_name);
            break;
        case MEDIA_TYPE_ANIME:
            snprintf(cache_key, sizeof(cache_key), "anime:%.200s",
                     has_text(info->show_name) ? info->show_name : info->clean_name);
            break;
        default:
            snprintf(cache_key, sizeof(cache_key), "movie:%.200s-%d", info->title, info->year);
            break;
    }

    uint64_t now = get_monotonic_ms();
    bool cached_found = false;
    if (artwork_cache_get(ctx, cache_key, now, out_url, out_max, &cached_found)) {
        return cached_found;
    }

    bool found = false;
    const char *q = (info->type == MEDIA_TYPE_TV_SHOW || info->type == MEDIA_TYPE_ANIME)
                    ? (has_text(info->show_name) ? info->show_name : info->clean_name)
                    : (has_text(info->clean_name) ? info->clean_name : info->title);

    switch (info->type) {
        case MEDIA_TYPE_ANIME:
            found = fetch_anilist_artwork(ctx, q, out_url, out_max);
            if (!found) found = fetch_tvmaze_artwork(ctx, q, out_url, out_max);
            if (!found) found = fetch_itunes_artwork(ctx, q, "tvShow", out_url, out_max);
            break;

        case MEDIA_TYPE_TV_SHOW:
            if (has_text(omdb_api_key)) {
                found = fetch_omdb_artwork(ctx, q, info->year, omdb_api_key, out_url, out_max);
            }
            if (!found) found = fetch_tvmaze_artwork(ctx, q, out_url, out_max);
            if (!found && has_text(tvdb_api_key)) {
                found = fetch_tvdb_artwork(ctx, q, "series", tvdb_api_key, out_url, out_max);
            }
            if (!found) found = fetch_itunes_artwork(ctx, q, "tvShow", out_url, out_max);
            break;

        case MEDIA_TYPE_MOVIE:
            if (has_text(omdb_api_key)) {
                found = fetch_omdb_artwork(ctx, q, info->year, omdb_api_key, out_url, out_max);
            }
            if (!found && has_text(tvdb_api_key)) {
                found = fetch_tvdb_artwork(ctx, q, "movie", tvdb_api_key, out_url, out_max);
            }
            if (!found) found = fetch_itunes_artwork(ctx, q, "movie", out_url, out_max);
            if (!found) found = fetch_itunes_artwork(ctx, q, NULL, out_url, out_max);
            break;

        case MEDIA_TYPE_MUSIC:
            found = fetch_musicbrainz_artwork(ctx, info->artist, info->album, out_url, out_max);
            if (!found) {
                char music_q[520];
                if (has_text(info->artist) && has_text(info->album)) {
                    snprintf(music_q, sizeof(music_q), "%.250s %.250s", info->artist, info->album);
                    found = fetch_itunes_artwork(ctx, music_q, "album", out_url, out_max);
                } else if (has_text(info->artist)) {
                    snprintf(music_q, sizeof(music_q), "%.250s %.250s", info->artist, info->title);
                    found = fetch_itunes_artwork(ctx, music_q, "song", out_url, out_max);
                } else if (has_text(info->album)) {
                    found = fetch_itunes_artwork(ctx, info->album, "album", out_url, out_max);
                } else if (has_text(info->title)) {
                    found = fetch_itunes_artwork(ctx, info->title, "song", out_url, out_max);
                }
            }
            break;

        default:
            if (has_text(omdb_api_key)) {
                found = fetch_omdb_artwork(ctx, q, info->year, omdb_api_key, out_url, out_max);
            }
            if (!found) found = fetch_itunes_artwork(ctx, q, NULL, out_url, out_max);
            break;
    }

    if (!is_cancelled(ctx)) {
        artwork_cache_put(ctx, cache_key, out_url, found && has_text(out_url), get_monotonic_ms());
    }
    return found && has_text(out_url);
}
