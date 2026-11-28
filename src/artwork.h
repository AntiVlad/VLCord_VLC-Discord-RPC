#ifndef ARTWORK_H
#define ARTWORK_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>
#endif

#define ARTWORK_CACHE_SIZE 32
#define ARTWORK_CACHE_POS_TTL_MS 3600000ULL
#define ARTWORK_CACHE_NEG_TTL_MS  600000ULL

typedef enum {
    MEDIA_TYPE_UNKNOWN,
    MEDIA_TYPE_TV_SHOW,
    MEDIA_TYPE_MOVIE,
    MEDIA_TYPE_MUSIC,
    MEDIA_TYPE_ANIME
} media_type_t;

typedef struct {
    media_type_t type;
    char title[256];            /* Track/episode title or movie title */
    char show_name[256];        /* TV show or anime series name */
    int season;
    int episode;
    int year;                   /* Release year if present */
    char artist[256];           /* Music: artist name */
    char album[256];            /* Music: album name */
    char clean_name[256];       /* Cleaned filename title */
} media_info_t;

typedef struct {
    const char *title;
    const char *artist;
    const char *album;
    const char *now_playing;
    const char *show_name;
    const char *season;
    const char *episode;
    const char *filename;
    const char *uri;
    bool has_video_es;
    bool has_audio_es;
} media_meta_input_t;

typedef struct {
    char key[256];
    char url[512];
    uint64_t timestamp_ms;
    bool valid;
    bool found;
} artwork_cache_entry_t;

typedef struct {
    artwork_cache_entry_t cache[ARTWORK_CACHE_SIZE];
    char tvdb_token[1024];
    uint64_t tvdb_token_time_ms;
    atomic_bool cancelled;
#ifdef _WIN32
    CRITICAL_SECTION cs;
    bool cs_initialized;
#endif
} artwork_ctx_t;

void artwork_init(artwork_ctx_t *ctx);
void artwork_cleanup(artwork_ctx_t *ctx);
void artwork_cancel(artwork_ctx_t *ctx);

bool artwork_url_encode(const char *in, char *out, size_t out_max);

void artwork_parse_filename(const char *in, char *out_title, size_t title_max,
                            int *out_year, int *out_season, int *out_episode,
                            bool *out_is_anime, bool *out_is_tv);

void artwork_detect_media(const media_meta_input_t *meta, media_info_t *out_info);

bool artwork_cache_get(artwork_ctx_t *ctx, const char *key, uint64_t now_ms,
                       char *out_url, size_t out_max, bool *out_found);
void artwork_cache_put(artwork_ctx_t *ctx, const char *key, const char *url,
                       bool found, uint64_t now_ms);

bool artwork_get_url(artwork_ctx_t *ctx, const media_info_t *info,
                     const char *tvdb_api_key, const char *omdb_api_key,
                     char *out_url, size_t out_max);

#endif /* ARTWORK_H */
