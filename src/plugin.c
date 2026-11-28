#include "vlc_compat.h"
#include <vlc_common.h>
#include <vlc_plugin.h>
#include <vlc_interface.h>
#include <vlc_playlist.h>
#include <vlc_input.h>

#include "discord_rpc.h"
#include "artwork.h"
#include "presence.h"

#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define DEFAULT_DISCORD_APP_ID "1529779460042395799"
#define POLL_INTERVAL_US       1500000

struct intf_sys_t {
    vlc_mutex_t lock;
    vlc_cond_t wait_cond;
    vlc_thread_t thread;
    bool b_die;

    discord_ipc_t ipc;
    artwork_ctx_t artwork;

    bool has_sent;
    presence_state_t last_sent;
    int64_t last_sent_wall_ms;
    char last_media_key[512];
    char cached_artwork_url[512];

    char app_id[64];
    char tvdb_key[128];
    char omdb_key[128];
};

static int Open(vlc_object_t *p_this);
static void Close(vlc_object_t *p_this);
static void *Run(void *data);

vlc_module_begin()
    set_shortname(N_("VLCord"))
    set_description(N_("Discord Rich Presence Integration with Dynamic Cover Art"))
    set_category(CAT_INTERFACE)
    set_subcategory(SUBCAT_INTERFACE_CONTROL)
    set_capability("interface", 0)
    add_shortcut("vlcord", "discord_rpc")
    set_callbacks(Open, Close)

    add_string("discord-rpc-appid", DEFAULT_DISCORD_APP_ID,
               N_("Discord App ID"),
               N_("Discord Application ID from Developer Portal"), false)
    add_password("discord-rpc-tvdb-key", "",
                 N_("TVDB API Key"),
                 N_("Optional TheTVDB v4 API key for TV and Movie poster lookup"), false)
    add_password("discord-rpc-omdb-key", "",
                 N_("OMDb API Key"),
                 N_("Optional OMDb API key for Movie and TV poster lookup"), false)
vlc_module_end()

VLC_META_EXPORT(copyright, VLC_COPYRIGHT_VIDEOLAN)
VLC_META_EXPORT(license, VLC_LICENSE_GPL_2_PLUS)

/* ─────────────────────────────────────────────────────────────
 * Cross-CRT Safe String Free for VLC Allocations
 * ───────────────────────────────────────────────────────────── */
typedef void (__cdecl *crt_free_fn_t)(void *);
static INIT_ONCE g_free_once = INIT_ONCE_STATIC_INIT;
static crt_free_fn_t g_vlc_free = NULL;

static const char *detect_vlccore_crt(void)
{
    HMODULE hVlc = GetModuleHandleA("libvlccore.dll");
    if (!hVlc) return "msvcrt.dll";

    const uint8_t *base = (const uint8_t *)hVlc;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return "msvcrt.dll";

    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return "msvcrt.dll";

    const IMAGE_DATA_DIRECTORY *imp_dir =
        &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (imp_dir->VirtualAddress == 0 || imp_dir->Size < sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
        return "msvcrt.dll";
    }

    const IMAGE_IMPORT_DESCRIPTOR *imp =
        (const IMAGE_IMPORT_DESCRIPTOR *)(base + imp_dir->VirtualAddress);
    while (imp->Name != 0) {
        const char *dll = (const char *)(base + imp->Name);
        if (_stricmp(dll, "ucrtbase.dll") == 0 ||
            _strnicmp(dll, "api-ms-win-crt-", 15) == 0) {
            return "ucrtbase.dll";
        }
        if (_stricmp(dll, "msvcrt.dll") == 0) {
            return "msvcrt.dll";
        }
        imp++;
    }
    return "msvcrt.dll";
}

static BOOL CALLBACK init_vlc_free_cb(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    (void)once; (void)param; (void)ctx;
    const char *crt_name = detect_vlccore_crt();
    HMODULE hCrt = GetModuleHandleA(crt_name);
    if (!hCrt) hCrt = LoadLibraryA(crt_name);
    if (hCrt) {
        FARPROC proc = GetProcAddress(hCrt, "free");
        if (proc) {
            /* Cast through uintptr_t avoids -Wcast-function-type */
            g_vlc_free = (crt_free_fn_t)(uintptr_t)proc;
        }
    }
    if (!g_vlc_free) g_vlc_free = free;
    return TRUE;
}

static void vlc_free_string(void *ptr)
{
    if (!ptr) return;
    InitOnceExecuteOnce(&g_free_once, init_vlc_free_cb, NULL, NULL);
    if (g_vlc_free) g_vlc_free(ptr);
}

/* ─────────────────────────────────────────────────────────────
 * Plugin Entry Points
 * ───────────────────────────────────────────────────────────── */
static int Open(vlc_object_t *p_this)
{
    intf_thread_t *p_intf = (intf_thread_t *)p_this;
    intf_sys_t *p_sys = (intf_sys_t *)calloc(1, sizeof(intf_sys_t));
    if (!p_sys) return VLC_ENOMEM;

    p_intf->p_sys = p_sys;
    vlc_mutex_init(&p_sys->lock);
    vlc_cond_init(&p_sys->wait_cond);
    artwork_init(&p_sys->artwork);

    char *psz_appid = var_InheritString(p_intf, "discord-rpc-appid");
    char *psz_tvdb  = var_InheritString(p_intf, "discord-rpc-tvdb-key");
    char *psz_omdb  = var_InheritString(p_intf, "discord-rpc-omdb-key");

    snprintf(p_sys->app_id, sizeof(p_sys->app_id), "%s",
             (psz_appid && psz_appid[0]) ? psz_appid : DEFAULT_DISCORD_APP_ID);
    snprintf(p_sys->tvdb_key, sizeof(p_sys->tvdb_key), "%s",
             psz_tvdb ? psz_tvdb : "");
    snprintf(p_sys->omdb_key, sizeof(p_sys->omdb_key), "%s",
             psz_omdb ? psz_omdb : "");

    vlc_free_string(psz_appid);
    vlc_free_string(psz_tvdb);
    vlc_free_string(psz_omdb);

    discord_ipc_init(&p_sys->ipc, p_sys->app_id);

    p_sys->b_die = false;
    if (vlc_clone(&p_sys->thread, Run, p_intf, VLC_THREAD_PRIORITY_LOW)) {
        artwork_cleanup(&p_sys->artwork);
        vlc_cond_destroy(&p_sys->wait_cond);
        vlc_mutex_destroy(&p_sys->lock);
        free(p_sys);
        p_intf->p_sys = NULL;
        return VLC_EGENERIC;
    }

    return VLC_SUCCESS;
}

static void Close(vlc_object_t *p_this)
{
    intf_thread_t *p_intf = (intf_thread_t *)p_this;
    intf_sys_t *p_sys = p_intf->p_sys;
    if (!p_sys) return;

    vlc_mutex_lock(&p_sys->lock);
    p_sys->b_die = true;
    artwork_cancel(&p_sys->artwork);
    vlc_cond_signal(&p_sys->wait_cond);
    vlc_mutex_unlock(&p_sys->lock);

    vlc_join(p_sys->thread, NULL);

    presence_clear(&p_sys->ipc);
    discord_ipc_disconnect(&p_sys->ipc);

    artwork_cleanup(&p_sys->artwork);
    vlc_cond_destroy(&p_sys->wait_cond);
    vlc_mutex_destroy(&p_sys->lock);
    free(p_sys);
    p_intf->p_sys = NULL;
}

static bool should_send_presence(const intf_sys_t *p_sys, const presence_state_t *cur, int64_t now_wall_ms)
{
    if (!p_sys->has_sent) return true;
    if (!p_sys->ipc.connected) return true;
    if (cur->state != p_sys->last_sent.state) return true;
    if (memcmp(&cur->media, &p_sys->last_sent.media, sizeof(cur->media)) != 0) return true;
    if (strcmp(cur->artwork_url, p_sys->last_sent.artwork_url) != 0) return true;

    bool cur_has_dur = cur->duration_ms > 0;
    bool prev_has_dur = p_sys->last_sent.duration_ms > 0;
    if (cur_has_dur != prev_has_dur) return true;
    if (llabs(cur->duration_ms - p_sys->last_sent.duration_ms) > 2500) return true;

    if (cur->state == PLAYSTATE_PLAYING) {
        int64_t elapsed_wall = now_wall_ms - p_sys->last_sent_wall_ms;
        int64_t expected_pos = p_sys->last_sent.position_ms +
                               (p_sys->last_sent.state == PLAYSTATE_PLAYING ? elapsed_wall : 0);
        if (llabs(cur->position_ms - expected_pos) > 2500) return true;
    } else if (cur->state == PLAYSTATE_PAUSED) {
        if (llabs(cur->position_ms - p_sys->last_sent.position_ms) > 2500) return true;
    }

    return false;
}

static void *Run(void *data)
{
    intf_thread_t *p_intf = (intf_thread_t *)data;
    intf_sys_t *p_sys = p_intf->p_sys;

    for (;;) {
        vlc_mutex_lock(&p_sys->lock);
        bool die = p_sys->b_die;
        vlc_mutex_unlock(&p_sys->lock);
        if (die) break;

        discord_ipc_poll(&p_sys->ipc);

        presence_state_t cur;
        memset(&cur, 0, sizeof(cur));
        cur.state = PLAYSTATE_STOPPED;

        playlist_t *p_playlist = pl_Get(p_intf);
        input_thread_t *p_input = p_playlist ? playlist_CurrentInput(p_playlist) : NULL;

        if (p_input) {
            input_item_t *p_item = input_GetItem(p_input);
            int i_state = (int)var_GetInteger(p_input, "state");

            if (p_item && (i_state == PLAYING_S || i_state == PAUSE_S)) {
                cur.state = (i_state == PAUSE_S) ? PLAYSTATE_PAUSED : PLAYSTATE_PLAYING;

                char *psz_title      = input_item_GetMeta(p_item, vlc_meta_Title);
                char *psz_artist     = input_item_GetMeta(p_item, vlc_meta_Artist);
                char *psz_album      = input_item_GetMeta(p_item, vlc_meta_Album);
                char *psz_nowplaying = input_item_GetMeta(p_item, vlc_meta_NowPlaying);
                char *psz_showname   = input_item_GetMeta(p_item, vlc_meta_ShowName);
                char *psz_season     = input_item_GetMeta(p_item, vlc_meta_Season);
                char *psz_episode    = input_item_GetMeta(p_item, vlc_meta_Episode);
                char *psz_name       = input_item_GetName(p_item);
                char *psz_uri        = input_item_GetURI(p_item);

                bool has_video_es = false;
                bool has_audio_es = false;
                vlc_mutex_lock(&p_item->lock);
                for (int i = 0; i < p_item->i_es; i++) {
                    if (p_item->es[i]) {
                        if (p_item->es[i]->i_cat == VIDEO_ES) has_video_es = true;
                        else if (p_item->es[i]->i_cat == AUDIO_ES) has_audio_es = true;
                    }
                }
                vlc_mutex_unlock(&p_item->lock);

                media_meta_input_t meta = {
                    .title        = psz_title,
                    .artist       = psz_artist,
                    .album        = psz_album,
                    .now_playing  = psz_nowplaying,
                    .show_name    = psz_showname,
                    .season       = psz_season,
                    .episode      = psz_episode,
                    .filename     = psz_name,
                    .uri          = psz_uri,
                    .has_video_es = has_video_es,
                    .has_audio_es = has_audio_es
                };
                artwork_detect_media(&meta, &cur.media);

                vlc_tick_t i_time   = var_GetInteger(p_input, "time");
                vlc_tick_t i_length = input_item_GetDuration(p_item);
                cur.position_ms = i_time > 0 ? (i_time / 1000) : 0;
                cur.duration_ms = i_length > 0 ? (i_length / 1000) : 0;

                vlc_free_string(psz_title);
                vlc_free_string(psz_artist);
                vlc_free_string(psz_album);
                vlc_free_string(psz_nowplaying);
                vlc_free_string(psz_showname);
                vlc_free_string(psz_season);
                vlc_free_string(psz_episode);
                vlc_free_string(psz_name);
                vlc_free_string(psz_uri);

                char media_key[512];
                snprintf(media_key, sizeof(media_key), "%d|%.120s|%.120s|%.100s|%.100s|%d",
                         (int)cur.media.type, cur.media.show_name, cur.media.title,
                         cur.media.artist, cur.media.album, cur.media.year);

                if (strcmp(media_key, p_sys->last_media_key) != 0) {
                    artwork_get_url(&p_sys->artwork, &cur.media,
                                    p_sys->tvdb_key, p_sys->omdb_key,
                                    p_sys->cached_artwork_url,
                                    sizeof(p_sys->cached_artwork_url));
                    snprintf(p_sys->last_media_key, sizeof(p_sys->last_media_key),
                             "%s", media_key);
                }
                snprintf(cur.artwork_url, sizeof(cur.artwork_url), "%s",
                         p_sys->cached_artwork_url);
            }

            vlc_object_release(p_input);
        }

        vlc_mutex_lock(&p_sys->lock);
        die = p_sys->b_die;
        vlc_mutex_unlock(&p_sys->lock);
        if (die) break;

        if (cur.state == PLAYSTATE_STOPPED) {
            p_sys->last_media_key[0] = '\0';
            p_sys->cached_artwork_url[0] = '\0';
            if (p_sys->has_sent && p_sys->last_sent.state != PLAYSTATE_STOPPED) {
                presence_clear(&p_sys->ipc);
                p_sys->last_sent.state = PLAYSTATE_STOPPED;
            }
        } else {
            int64_t now_wall = (int64_t)GetTickCount64();
            if (should_send_presence(p_sys, &cur, now_wall)) {
                presence_update(&p_sys->ipc, &cur);
                p_sys->last_sent = cur;
                p_sys->last_sent_wall_ms = (int64_t)GetTickCount64();
                p_sys->has_sent = true;
            }
        }

        vlc_mutex_lock(&p_sys->lock);
        if (!p_sys->b_die) {
            vlc_cond_timedwait(&p_sys->wait_cond, &p_sys->lock, mdate() + POLL_INTERVAL_US);
        }
        vlc_mutex_unlock(&p_sys->lock);
    }

    return NULL;
}
