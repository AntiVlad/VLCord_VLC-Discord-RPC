#include "presence.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static void ensure_min_len(char *buf, size_t buf_size, const char *fallback)
{
    if (strlen(buf) < 2) {
        snprintf(buf, buf_size, "%s", fallback);
    }
}

bool presence_build_activity(const presence_state_t *state, int64_t now_sec,
                             discord_activity_t *out_act)
{
    if (!state || !out_act || state->state == PLAYSTATE_STOPPED) return false;

    memset(out_act, 0, sizeof(*out_act));
    const char *paused_suffix = (state->state == PLAYSTATE_PAUSED) ? " (Paused)" : "";

    if (state->media.type == MEDIA_TYPE_MUSIC) {
        out_act->type = 2; /* Listening */
        snprintf(out_act->details, sizeof(out_act->details), "%.127s",
                 state->media.title[0] ? state->media.title : "Audio Track");

        if (state->media.artist[0] && state->media.album[0]) {
            snprintf(out_act->state, sizeof(out_act->state), "%.56s — %.56s%s",
                     state->media.artist, state->media.album, paused_suffix);
        } else if (state->media.artist[0]) {
            snprintf(out_act->state, sizeof(out_act->state), "%.118s%s",
                     state->media.artist, paused_suffix);
        } else if (state->media.album[0]) {
            snprintf(out_act->state, sizeof(out_act->state), "%.118s%s",
                     state->media.album, paused_suffix);
        } else {
            snprintf(out_act->state, sizeof(out_act->state), "Listening%s", paused_suffix);
        }
    } else if (state->media.type == MEDIA_TYPE_TV_SHOW) {
        out_act->type = 3; /* Watching */
        const char *show = state->media.show_name[0]
                           ? state->media.show_name
                           : state->media.title;
        snprintf(out_act->details, sizeof(out_act->details), "%.127s", show);
        snprintf(out_act->state, sizeof(out_act->state), "%.118s%s",
                 state->media.title[0] ? state->media.title : "Watching", paused_suffix);
    } else if (state->media.type == MEDIA_TYPE_ANIME) {
        out_act->type = 3; /* Watching */
        const char *anime_name = state->media.show_name[0]
                                 ? state->media.show_name
                                 : state->media.title;
        snprintf(out_act->details, sizeof(out_act->details), "%.127s", anime_name);
        if (state->media.episode > 0) {
            snprintf(out_act->state, sizeof(out_act->state), "Episode %02d%s",
                     state->media.episode, paused_suffix);
        } else {
            snprintf(out_act->state, sizeof(out_act->state), "Watching Anime%s", paused_suffix);
        }
    } else {
        out_act->type = 3; /* Watching */
        snprintf(out_act->details, sizeof(out_act->details), "%.127s", state->media.title);
        snprintf(out_act->state, sizeof(out_act->state), "Watching%s", paused_suffix);
    }

    ensure_min_len(out_act->details, sizeof(out_act->details), "VLC Media Player");
    ensure_min_len(out_act->state, sizeof(out_act->state),
                   state->state == PLAYSTATE_PAUSED ? "Paused" : "Playing");

    if (state->artwork_url[0] != '\0') {
        snprintf(out_act->large_image, sizeof(out_act->large_image), "%.511s", state->artwork_url);
    } else {
        snprintf(out_act->large_image, sizeof(out_act->large_image), "vlc_logo");
    }

    if (state->media.type == MEDIA_TYPE_TV_SHOW || state->media.type == MEDIA_TYPE_ANIME) {
        snprintf(out_act->large_text, sizeof(out_act->large_text), "%.127s",
                 state->media.show_name[0] ? state->media.show_name : state->media.clean_name);
    } else if (state->media.type == MEDIA_TYPE_MUSIC) {
        if (state->media.artist[0] && state->media.album[0]) {
            snprintf(out_act->large_text, sizeof(out_act->large_text), "%.60s - %.60s",
                     state->media.artist, state->media.album);
        } else if (state->media.album[0]) {
            snprintf(out_act->large_text, sizeof(out_act->large_text), "%.127s", state->media.album);
        } else if (state->media.artist[0]) {
            snprintf(out_act->large_text, sizeof(out_act->large_text), "%.127s", state->media.artist);
        } else {
            snprintf(out_act->large_text, sizeof(out_act->large_text), "%.127s", out_act->details);
        }
    } else {
        snprintf(out_act->large_text, sizeof(out_act->large_text), "%.127s", out_act->details);
    }
    ensure_min_len(out_act->large_text, sizeof(out_act->large_text), "VLC Media Player");

    if (state->state == PLAYSTATE_PLAYING) {
        snprintf(out_act->small_image, sizeof(out_act->small_image), "playing");
        snprintf(out_act->small_text, sizeof(out_act->small_text), "%s",
                 state->media.type == MEDIA_TYPE_MUSIC ? "Listening" : "Watching");
    } else {
        snprintf(out_act->small_image, sizeof(out_act->small_image), "paused");
        snprintf(out_act->small_text, sizeof(out_act->small_text), "Paused");
    }

    if (state->state == PLAYSTATE_PLAYING) {
        int64_t elapsed_sec = state->position_ms > 0 ? (state->position_ms / 1000) : 0;
        out_act->start_timestamp = now_sec - elapsed_sec;

        if (state->duration_ms > 0) {
            int64_t total_sec = state->duration_ms / 1000;
            int64_t remaining_sec = total_sec - elapsed_sec;
            if (remaining_sec > 0) {
                out_act->end_timestamp = now_sec + remaining_sec;
            }
        }
    }

    snprintf(out_act->buttons[0].label, sizeof(out_act->buttons[0].label), "Get VLCord");
    snprintf(out_act->buttons[0].url, sizeof(out_act->buttons[0].url),
             "https://github.com/AntiVlad/VLCord_VLC-Discord-RPC");
    out_act->button_count = 1;

    return true;
}

void presence_update(discord_ipc_t *ipc, const presence_state_t *state)
{
    if (!ipc || !state) return;

    if (state->state == PLAYSTATE_STOPPED) {
        discord_ipc_clear_activity(ipc);
        return;
    }

    discord_activity_t act;
    if (presence_build_activity(state, (int64_t)time(NULL), &act)) {
        discord_ipc_set_activity(ipc, &act);
    }
}

void presence_clear(discord_ipc_t *ipc)
{
    if (ipc) {
        discord_ipc_clear_activity(ipc);
    }
}
