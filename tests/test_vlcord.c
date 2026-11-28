#include "artwork.h"
#include "discord_rpc.h"
#include "json.h"
#include "presence.h"

#include <stdio.h>
#include <string.h>

static int g_failures = 0;

#define ASSERT_TRUE(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: expected true: %s\n", __FILE__, __LINE__, #cond); \
        g_failures++; \
    } \
} while (0)

#define ASSERT_FALSE(cond) ASSERT_TRUE(!(cond))

#define ASSERT_INT_EQ(a, b) do { \
    int _va = (a); \
    int _vb = (b); \
    if (_va != _vb) { \
        fprintf(stderr, "FAIL %s:%d: %s == %d, expected %d\n", __FILE__, __LINE__, #a, _va, _vb); \
        g_failures++; \
    } \
} while (0)

#define ASSERT_I64_EQ(a, b) do { \
    long long _va = (long long)(a); \
    long long _vb = (long long)(b); \
    if (_va != _vb) { \
        fprintf(stderr, "FAIL %s:%d: %s == %lld, expected %lld\n", __FILE__, __LINE__, #a, _va, _vb); \
        g_failures++; \
    } \
} while (0)

#define ASSERT_STR_EQ(a, b) do { \
    const char *_sa = (a); \
    const char *_sb = (b); \
    if (!_sa || !_sb || strcmp(_sa, _sb) != 0) { \
        fprintf(stderr, "FAIL %s:%d: %s == \"%s\", expected \"%s\"\n", \
                __FILE__, __LINE__, #a, _sa ? _sa : "(null)", _sb ? _sb : "(null)"); \
        g_failures++; \
    } \
} while (0)

static void test_json_escape(void)
{
    char out[64];

    ASSERT_FALSE(json_escape_string("abc", NULL, 10));
    ASSERT_FALSE(json_escape_string("abc", out, 0));

    ASSERT_TRUE(json_escape_string(NULL, out, sizeof(out)));
    ASSERT_STR_EQ(out, "");

    ASSERT_TRUE(json_escape_string("a\"b\\c\n\r\t\b\f\x01", out, sizeof(out)));
    ASSERT_STR_EQ(out, "a\\\"b\\\\c\\n\\r\\t\\b\\f\\u0001");

    /* Preserve valid UTF-8 and avoid splitting a 3-byte UTF-8 sequence on truncation */
    ASSERT_TRUE(json_escape_string("Am\xC3\xA9lie", out, sizeof(out)));
    ASSERT_STR_EQ(out, "Am\xC3\xA9lie");

    char small_buf[4];
    /* "A" + 3-byte char "\xE9\x80\xB2" cannot fit in 4 bytes (3 chars + NUL) */
    ASSERT_FALSE(json_escape_string("A\xE9\x80\xB2", small_buf, sizeof(small_buf)));
    ASSERT_STR_EQ(small_buf, "A");
}

static void test_json_extract(void)
{
    char out[256];

    /* Must not match key inside a string value */
    const char *nested_val = "{\"note\":\"\\\"Poster\\\": \\\"fake\\\"\",\"Poster\":\"https://example.com/a\\u0026b\\/c.jpg\"}";
    ASSERT_TRUE(json_extract_string(nested_val, "Poster", out, sizeof(out)));
    ASSERT_STR_EQ(out, "https://example.com/a&b/c.jpg");

    /* Must reject non-string value rather than scanning later array elements */
    const char *null_val = "{\"extraLarge\":null,\"other\":{\"extraLarge\":\"https://wrong\"}}";
    ASSERT_FALSE(json_extract_string(null_val, "extraLarge", out, sizeof(out)));

    /* Decodes escaped quotes and newlines */
    const char *escaped = "{\"title\":\"Line1\\n\\\"Quote\\\"\\\\Slash\"}";
    ASSERT_TRUE(json_extract_string(escaped, "title", out, sizeof(out)));
    ASSERT_STR_EQ(out, "Line1\n\"Quote\"\\Slash");

    ASSERT_FALSE(json_extract_string(escaped, "missing", out, sizeof(out)));
}

static void test_url_encode(void)
{
    char out[256];
    ASSERT_TRUE(artwork_url_encode("Am\xC3\xA9lie & Friends (2001)-_~.", out, sizeof(out)));
    ASSERT_STR_EQ(out, "Am%C3%A9lie%20%26%20Friends%20%282001%29-_~.");

    char tiny[5];
    ASSERT_FALSE(artwork_url_encode("a b", tiny, sizeof(tiny)));
    ASSERT_STR_EQ(tiny, "a%20");
}

static void test_parse_filename(void)
{
    char title[256];
    int year = 0, season = 0, episode = 0;
    bool is_anime = false, is_tv = false;

    /* Mixed separators + year inside parentheses */
    artwork_parse_filename("C:/Media\\Movies\\Inception (2010) [1080p].mkv",
                           title, sizeof(title), &year, &season, &episode, &is_anime, &is_tv);
    ASSERT_STR_EQ(title, "Inception");
    ASSERT_INT_EQ(year, 2010);
    ASSERT_FALSE(is_anime);
    ASSERT_FALSE(is_tv);

    /* Year-titled movies */
    artwork_parse_filename("1917 (2019).m4v",
                           title, sizeof(title), &year, &season, &episode, &is_anime, &is_tv);
    ASSERT_STR_EQ(title, "1917");
    ASSERT_INT_EQ(year, 2019);

    artwork_parse_filename("2001.A.Space.Odyssey.1968.BluRay.mov",
                           title, sizeof(title), &year, &season, &episode, &is_anime, &is_tv);
    ASSERT_STR_EQ(title, "2001 A Space Odyssey");
    ASSERT_INT_EQ(year, 1968);

    /* Unclosed parenthesis preserved */
    artwork_parse_filename("Title (Part 1.mkv",
                           title, sizeof(title), &year, &season, &episode, &is_anime, &is_tv);
    ASSERT_STR_EQ(title, "Title (Part 1");

    /* TV SxxExx and 1x02 formats */
    artwork_parse_filename("Severance.S02E05.1080p.WEB-DL.mkv",
                           title, sizeof(title), &year, &season, &episode, &is_anime, &is_tv);
    ASSERT_STR_EQ(title, "Severance");
    ASSERT_TRUE(is_tv);
    ASSERT_INT_EQ(season, 2);
    ASSERT_INT_EQ(episode, 5);

    artwork_parse_filename("House.1x02.DVDRip.avi",
                           title, sizeof(title), &year, &season, &episode, &is_anime, &is_tv);
    ASSERT_STR_EQ(title, "House");
    ASSERT_TRUE(is_tv);
    ASSERT_INT_EQ(season, 1);
    ASSERT_INT_EQ(episode, 2);

    /* Anime with uploader tag and episode dash */
    artwork_parse_filename("[SubsPlease] Frieren - 01 [1080p].mkv",
                           title, sizeof(title), &year, &season, &episode, &is_anime, &is_tv);
    ASSERT_STR_EQ(title, "Frieren");
    ASSERT_TRUE(is_anime);
    ASSERT_INT_EQ(episode, 1);

    /* Non-anime uploader tag "David" must not misclassify */
    artwork_parse_filename("[David] Ocean Documentary (2022).mkv",
                           title, sizeof(title), &year, &season, &episode, &is_anime, &is_tv);
    ASSERT_STR_EQ(title, "Ocean Documentary");
    ASSERT_INT_EQ(year, 2022);
    ASSERT_FALSE(is_anime);
}

static void test_detect_media(void)
{
    media_info_t info;

    /* Audio by extension even with embedded album art (has_video_es = true) and missing tags */
    media_meta_input_t mp3_meta = {
        .filename = "01 - Track One.MP3",
        .has_video_es = true,
        .has_audio_es = true
    };
    artwork_detect_media(&mp3_meta, &info);
    ASSERT_INT_EQ(info.type, MEDIA_TYPE_MUSIC);
    ASSERT_STR_EQ(info.title, "01 - Track One");

    /* Audio by ES flags */
    media_meta_input_t opus_meta = {
        .title = "Synthwave Mix",
        .has_audio_es = true,
        .has_video_es = false
    };
    artwork_detect_media(&opus_meta, &info);
    ASSERT_INT_EQ(info.type, MEDIA_TYPE_MUSIC);
    ASSERT_STR_EQ(info.title, "Synthwave Mix");

    /* Radio stream */
    media_meta_input_t stream_meta = {
        .now_playing = "Artist - Song",
        .has_audio_es = true,
        .has_video_es = false
    };
    artwork_detect_media(&stream_meta, &info);
    ASSERT_INT_EQ(info.type, MEDIA_TYPE_MUSIC);
    ASSERT_STR_EQ(info.title, "Artist - Song");

    /* Native VLC TV metadata */
    media_meta_input_t tv_meta = {
        .show_name = "Andor",
        .season = "1",
        .episode = "10",
        .filename = "episode.mkv",
        .has_video_es = true
    };
    artwork_detect_media(&tv_meta, &info);
    ASSERT_INT_EQ(info.type, MEDIA_TYPE_TV_SHOW);
    ASSERT_STR_EQ(info.show_name, "Andor");
    ASSERT_STR_EQ(info.title, "S01E10");
    ASSERT_INT_EQ(info.season, 1);
    ASSERT_INT_EQ(info.episode, 10);

    /* Case-insensitive extension stripping on movie title */
    media_meta_input_t mov_meta = {
        .title = "Dune.Part.Two.2024.MKV",
        .filename = "Dune.Part.Two.2024.MKV",
        .has_video_es = true
    };
    artwork_detect_media(&mov_meta, &info);
    ASSERT_INT_EQ(info.type, MEDIA_TYPE_MOVIE);
    ASSERT_STR_EQ(info.title, "Dune Part Two");
    ASSERT_INT_EQ(info.year, 2024);
}

static void test_artwork_cache(void)
{
    artwork_ctx_t ctx;
    artwork_init(&ctx);

    char url[512];
    bool found = false;

    /* Positive hit & TTL expiry */
    artwork_cache_put(&ctx, "movie:Dune-2021", "https://img/dune.jpg", true, 1000);
    ASSERT_TRUE(artwork_cache_get(&ctx, "movie:Dune-2021", 2000, url, sizeof(url), &found));
    ASSERT_TRUE(found);
    ASSERT_STR_EQ(url, "https://img/dune.jpg");
    ASSERT_FALSE(artwork_cache_get(&ctx, "movie:Dune-2021", 1000 + ARTWORK_CACHE_POS_TTL_MS, url, sizeof(url), &found));

    /* Negative miss caching & shorter TTL */
    artwork_cache_put(&ctx, "movie:HomeVideo-0", "", false, 5000);
    ASSERT_TRUE(artwork_cache_get(&ctx, "movie:HomeVideo-0", 6000, url, sizeof(url), &found));
    ASSERT_FALSE(found);
    ASSERT_STR_EQ(url, "");
    ASSERT_FALSE(artwork_cache_get(&ctx, "movie:HomeVideo-0", 5000 + ARTWORK_CACHE_NEG_TTL_MS, url, sizeof(url), &found));

    /* Deterministic oldest eviction when exceeding ARTWORK_CACHE_SIZE */
    for (int i = 0; i < ARTWORK_CACHE_SIZE + 5; i++) {
        char k[64], u[64];
        snprintf(k, sizeof(k), "key:%d", i);
        snprintf(u, sizeof(u), "https://img/%d.jpg", i);
        artwork_cache_put(&ctx, k, u, true, (uint64_t)(10000 + i * 10));
    }
    /* First 5 entries (0..4) should have been evicted; entry 5+ should remain */
    ASSERT_FALSE(artwork_cache_get(&ctx, "key:0", 20000, url, sizeof(url), &found));
    ASSERT_TRUE(artwork_cache_get(&ctx, "key:5", 20000, url, sizeof(url), &found));
    ASSERT_STR_EQ(url, "https://img/5.jpg");

    artwork_cleanup(&ctx);
}

static void test_presence_and_ipc_builders(void)
{
    presence_state_t st;
    discord_activity_t act;

    /* Music without album */
    memset(&st, 0, sizeof(st));
    st.state = PLAYSTATE_PAUSED;
    st.media.type = MEDIA_TYPE_MUSIC;
    snprintf(st.media.title, sizeof(st.media.title), "Track");
    snprintf(st.media.artist, sizeof(st.media.artist), "ArtistOnly");
    ASSERT_TRUE(presence_build_activity(&st, 1700000000, &act));
    ASSERT_INT_EQ(act.type, 2);
    ASSERT_STR_EQ(act.state, "ArtistOnly (Paused)");
    ASSERT_STR_EQ(act.large_text, "ArtistOnly");
    ASSERT_STR_EQ(act.buttons[0].label, "Get VLCord");
    ASSERT_STR_EQ(act.buttons[0].url, "https://github.com/AntiVlad/VLCord_VLC-Discord-RPC");

    /* Anime with episode + live stream (duration_ms == 0) */
    memset(&st, 0, sizeof(st));
    st.state = PLAYSTATE_PLAYING;
    st.media.type = MEDIA_TYPE_ANIME;
    snprintf(st.media.show_name, sizeof(st.media.show_name), "Frieren");
    st.media.episode = 1;
    st.position_ms = 125000;
    st.duration_ms = 0;
    ASSERT_TRUE(presence_build_activity(&st, 1700000000, &act));
    ASSERT_STR_EQ(act.state, "Episode 01");
    ASSERT_I64_EQ(act.start_timestamp, 1700000000 - 125);
    ASSERT_I64_EQ(act.end_timestamp, 0);

    /* Short title padded to >= 2 chars */
    memset(&st, 0, sizeof(st));
    st.state = PLAYSTATE_PLAYING;
    st.media.type = MEDIA_TYPE_MOVIE;
    snprintf(st.media.title, sizeof(st.media.title), "X");
    ASSERT_TRUE(presence_build_activity(&st, 1700000000, &act));
    ASSERT_TRUE(strlen(act.details) >= 2);

    /* IPC payload builders escape injected quotes and control chars */
    char payload[4096];
    int hlen = discord_ipc_build_handshake_payload("123\"bad", payload, sizeof(payload));
    ASSERT_TRUE(hlen > 0);
    ASSERT_STR_EQ(payload, "{\"v\":1,\"client_id\":\"123\\\"bad\"}");

    snprintf(act.details, sizeof(act.details), "Movie \"1\"\t\x02");
    int alen = discord_ipc_build_activity_payload(&act, 4242, 7, payload, sizeof(payload));
    ASSERT_TRUE(alen > 0);
    ASSERT_TRUE(strstr(payload, "\"details\":\"Movie \\\"1\\\"\\t\\u0002\"") != NULL);
    ASSERT_TRUE(strstr(payload, "\"pid\":4242") != NULL);
    ASSERT_TRUE(strstr(payload, "\"nonce\":\"7\"") != NULL);

    /* Truncation returns -1 cleanly */
    char tiny[16];
    ASSERT_INT_EQ(discord_ipc_build_activity_payload(&act, 1, 1, tiny, sizeof(tiny)), -1);
    ASSERT_INT_EQ(discord_ipc_build_clear_payload(1, 1, tiny, sizeof(tiny)), -1);
}

int main(void)
{
    test_json_escape();
    test_json_extract();
    test_url_encode();
    test_parse_filename();
    test_detect_media();
    test_artwork_cache();
    test_presence_and_ipc_builders();

    if (g_failures > 0) {
        fprintf(stderr, "%d test assertion(s) failed.\n", g_failures);
        return 1;
    }
    printf("All VLCord unit tests passed.\n");
    return 0;
}
