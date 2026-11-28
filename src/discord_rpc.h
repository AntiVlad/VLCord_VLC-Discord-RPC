#ifndef DISCORD_RPC_H
#define DISCORD_RPC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>
#endif

typedef struct {
    int type;                /* 0=Playing, 2=Listening, 3=Watching */
    char details[128];
    char state[128];
    char large_image[512];
    char large_text[128];
    char small_image[64];
    char small_text[64];
    int64_t start_timestamp;
    int64_t end_timestamp;

    struct {
        char label[32];
        char url[256];
    } buttons[2];
    int button_count;
} discord_activity_t;

typedef struct {
#ifdef _WIN32
    HANDLE pipe;
#else
    int pipe;
#endif
    bool connected;
    bool has_sent_activity;
    char client_id[64];
    uint32_t nonce;
    uint64_t last_update_time;
} discord_ipc_t;

bool discord_ipc_init(discord_ipc_t *ipc, const char *client_id);
bool discord_ipc_connect(discord_ipc_t *ipc);
void discord_ipc_disconnect(discord_ipc_t *ipc);
void discord_ipc_poll(discord_ipc_t *ipc);
bool discord_ipc_set_activity(discord_ipc_t *ipc, const discord_activity_t *activity);
bool discord_ipc_clear_activity(discord_ipc_t *ipc);

/* Pure JSON payload builders (return byte length on success, or -1 on error/truncation) */
int discord_ipc_build_handshake_payload(const char *client_id, char *out, size_t out_max);
int discord_ipc_build_activity_payload(const discord_activity_t *activity, uint32_t pid,
                                       uint32_t nonce, char *out, size_t out_max);
int discord_ipc_build_clear_payload(uint32_t pid, uint32_t nonce, char *out, size_t out_max);

#endif /* DISCORD_RPC_H */
