#include "discord_rpc.h"
#include "json.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#endif

#define IPC_OPCODE_HANDSHAKE 0
#define IPC_OPCODE_FRAME     1
#define IPC_OPCODE_CLOSE     2
#define IPC_OPCODE_PING      3
#define IPC_OPCODE_PONG      4

#define DISCORD_IPC_MAX_FRAME 65536U

#pragma pack(push, 1)
typedef struct {
    uint32_t opcode;
    uint32_t length;
} ipc_header_t;
#pragma pack(pop)

bool discord_ipc_init(discord_ipc_t *ipc, const char *client_id)
{
    if (!ipc || !client_id) return false;
    memset(ipc, 0, sizeof(*ipc));
#ifdef _WIN32
    ipc->pipe = INVALID_HANDLE_VALUE;
#else
    ipc->pipe = -1;
#endif
    ipc->connected = false;
    ipc->has_sent_activity = false;
    snprintf(ipc->client_id, sizeof(ipc->client_id), "%s", client_id);
    ipc->nonce = 1;
    ipc->last_update_time = 0;
    return true;
}

int discord_ipc_build_handshake_payload(const char *client_id, char *out, size_t out_max)
{
    if (!client_id || !out || out_max == 0) return -1;

    char safe_id[256];
    if (!json_escape_string(client_id, safe_id, sizeof(safe_id))) {
        return -1;
    }

    int len = snprintf(out, out_max, "{\"v\":1,\"client_id\":\"%s\"}", safe_id);
    if (len < 0 || (size_t)len >= out_max) return -1;
    return len;
}

int discord_ipc_build_activity_payload(const discord_activity_t *activity, uint32_t pid,
                                       uint32_t nonce, char *out, size_t out_max)
{
    if (!activity || !out || out_max == 0) return -1;

    char safe_details[512];
    char safe_state[512];
    char safe_large_img[1024];
    char safe_large_text[512];
    char safe_small_img[256];
    char safe_small_text[256];

    json_escape_string(activity->details, safe_details, sizeof(safe_details));
    json_escape_string(activity->state, safe_state, sizeof(safe_state));
    json_escape_string(activity->large_image, safe_large_img, sizeof(safe_large_img));
    json_escape_string(activity->large_text, safe_large_text, sizeof(safe_large_text));
    json_escape_string(activity->small_image, safe_small_img, sizeof(safe_small_img));
    json_escape_string(activity->small_text, safe_small_text, sizeof(safe_small_text));

    char timestamps_json[256] = "";
    if (activity->start_timestamp > 0 && activity->end_timestamp > 0) {
        int tlen = snprintf(timestamps_json, sizeof(timestamps_json),
                            ",\"timestamps\":{\"start\":%" PRId64 ",\"end\":%" PRId64 "}",
                            activity->start_timestamp, activity->end_timestamp);
        if (tlen < 0 || (size_t)tlen >= sizeof(timestamps_json)) return -1;
    } else if (activity->start_timestamp > 0) {
        int tlen = snprintf(timestamps_json, sizeof(timestamps_json),
                            ",\"timestamps\":{\"start\":%" PRId64 "}",
                            activity->start_timestamp);
        if (tlen < 0 || (size_t)tlen >= sizeof(timestamps_json)) return -1;
    } else if (activity->end_timestamp > 0) {
        int tlen = snprintf(timestamps_json, sizeof(timestamps_json),
                            ",\"timestamps\":{\"end\":%" PRId64 "}",
                            activity->end_timestamp);
        if (tlen < 0 || (size_t)tlen >= sizeof(timestamps_json)) return -1;
    }

    char buttons_json[2048] = "";
    if (activity->button_count > 0) {
        size_t bpos = 0;
        int w = snprintf(buttons_json + bpos, sizeof(buttons_json) - bpos, ",\"buttons\":[");
        if (w < 0 || (size_t)w >= sizeof(buttons_json) - bpos) return -1;
        bpos += (size_t)w;

        for (int i = 0; i < activity->button_count && i < 2; i++) {
            char safe_label[128];
            char safe_url[1024];
            json_escape_string(activity->buttons[i].label, safe_label, sizeof(safe_label));
            json_escape_string(activity->buttons[i].url, safe_url, sizeof(safe_url));

            if (i > 0) {
                w = snprintf(buttons_json + bpos, sizeof(buttons_json) - bpos, ",");
                if (w < 0 || (size_t)w >= sizeof(buttons_json) - bpos) return -1;
                bpos += (size_t)w;
            }

            w = snprintf(buttons_json + bpos, sizeof(buttons_json) - bpos,
                         "{\"label\":\"%s\",\"url\":\"%s\"}", safe_label, safe_url);
            if (w < 0 || (size_t)w >= sizeof(buttons_json) - bpos) return -1;
            bpos += (size_t)w;
        }

        w = snprintf(buttons_json + bpos, sizeof(buttons_json) - bpos, "]");
        if (w < 0 || (size_t)w >= sizeof(buttons_json) - bpos) return -1;
    }

    int len = snprintf(out, out_max,
        "{"
            "\"cmd\":\"SET_ACTIVITY\","
            "\"args\":{"
                "\"pid\":%" PRIu32 ","
                "\"activity\":{"
                    "\"type\":%d,"
                    "\"details\":\"%s\","
                    "\"state\":\"%s\""
                    "%s,"
                    "\"assets\":{"
                        "\"large_image\":\"%s\","
                        "\"large_text\":\"%s\","
                        "\"small_image\":\"%s\","
                        "\"small_text\":\"%s\""
                    "}"
                    "%s"
                "}"
            "},"
            "\"nonce\":\"%" PRIu32 "\""
        "}",
        pid,
        activity->type,
        safe_details,
        safe_state,
        timestamps_json,
        safe_large_img,
        safe_large_text,
        safe_small_img,
        safe_small_text,
        buttons_json,
        nonce
    );

    if (len < 0 || (size_t)len >= out_max) return -1;
    return len;
}

int discord_ipc_build_clear_payload(uint32_t pid, uint32_t nonce, char *out, size_t out_max)
{
    if (!out || out_max == 0) return -1;

    int len = snprintf(out, out_max,
        "{"
            "\"cmd\":\"SET_ACTIVITY\","
            "\"args\":{"
                "\"pid\":%" PRIu32 ","
                "\"activity\":null"
            "},"
            "\"nonce\":\"%" PRIu32 "\""
        "}",
        pid,
        nonce
    );

    if (len < 0 || (size_t)len >= out_max) return -1;
    return len;
}

#ifdef _WIN32

static bool write_frame(HANDLE pipe, uint32_t opcode, const char *payload, uint32_t len)
{
    if (pipe == INVALID_HANDLE_VALUE) return false;
    if (len > DISCORD_IPC_MAX_FRAME) return false;
    if (len > 0 && !payload) return false;

    uint8_t stack_buf[8192 + sizeof(ipc_header_t)];
    uint8_t *frame = stack_buf;
    size_t total_len = sizeof(ipc_header_t) + (size_t)len;

    if (total_len > sizeof(stack_buf)) {
        frame = (uint8_t *)malloc(total_len);
        if (!frame) return false;
    }

    ipc_header_t header;
    header.opcode = opcode;
    header.length = len;
    memcpy(frame, &header, sizeof(header));
    if (len > 0) {
        memcpy(frame + sizeof(header), payload, len);
    }

    DWORD written = 0;
    BOOL ok = WriteFile(pipe, frame, (DWORD)total_len, &written, NULL);

    if (frame != stack_buf) {
        free(frame);
    }

    return ok && written == (DWORD)total_len;
}

static bool read_exact(HANDLE pipe, void *buf, DWORD len)
{
    uint8_t *p = (uint8_t *)buf;
    DWORD total = 0;
    while (total < len) {
        DWORD n = 0;
        if (!ReadFile(pipe, p + total, len - total, &n, NULL) || n == 0) {
            return false;
        }
        total += n;
    }
    return true;
}

void discord_ipc_poll(discord_ipc_t *ipc)
{
    if (!ipc || !ipc->connected || ipc->pipe == INVALID_HANDLE_VALUE) return;

    for (int iter = 0; iter < 32; iter++) {
        DWORD avail = 0;
        if (!PeekNamedPipe(ipc->pipe, NULL, 0, NULL, &avail, NULL)) {
            discord_ipc_disconnect(ipc);
            break;
        }
        if (avail < sizeof(ipc_header_t)) {
            break;
        }

        ipc_header_t resp_header;
        if (!read_exact(ipc->pipe, &resp_header, sizeof(resp_header))) {
            discord_ipc_disconnect(ipc);
            break;
        }

        if (resp_header.length > DISCORD_IPC_MAX_FRAME) {
            discord_ipc_disconnect(ipc);
            break;
        }

        char *resp_buf = NULL;
        if (resp_header.length > 0) {
            resp_buf = (char *)malloc((size_t)resp_header.length + 1);
            if (!resp_buf || !read_exact(ipc->pipe, resp_buf, resp_header.length)) {
                free(resp_buf);
                discord_ipc_disconnect(ipc);
                break;
            }
            resp_buf[resp_header.length] = '\0';
        }

        if (resp_header.opcode == IPC_OPCODE_CLOSE) {
            free(resp_buf);
            discord_ipc_disconnect(ipc);
            break;
        }

        if (resp_header.opcode == IPC_OPCODE_PING) {
            bool pong_ok = write_frame(ipc->pipe, IPC_OPCODE_PONG, resp_buf, resp_header.length);
            free(resp_buf);
            if (!pong_ok) {
                discord_ipc_disconnect(ipc);
                break;
            }
            continue;
        }

        free(resp_buf);
    }
}

bool discord_ipc_connect(discord_ipc_t *ipc)
{
    if (!ipc) return false;
    if (ipc->connected && ipc->pipe != INVALID_HANDLE_VALUE) return true;

    char pipe_path[128];
    for (int i = 0; i < 10; i++) {
        snprintf(pipe_path, sizeof(pipe_path), "\\\\.\\pipe\\discord-ipc-%d", i);
        ipc->pipe = CreateFileA(pipe_path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (ipc->pipe != INVALID_HANDLE_VALUE) {
            break;
        }
    }

    if (ipc->pipe == INVALID_HANDLE_VALUE) {
        ipc->connected = false;
        return false;
    }

    char payload[512];
    int payload_len = discord_ipc_build_handshake_payload(ipc->client_id, payload, sizeof(payload));
    if (payload_len < 0 || !write_frame(ipc->pipe, IPC_OPCODE_HANDSHAKE, payload, (uint32_t)payload_len)) {
        CloseHandle(ipc->pipe);
        ipc->pipe = INVALID_HANDLE_VALUE;
        ipc->connected = false;
        return false;
    }

    /* Wait up to 2s for Discord's READY frame without blocking indefinitely */
    DWORD avail = 0;
    bool ready_avail = false;
    for (int wait_ms = 0; wait_ms < 2000; wait_ms += 20) {
        if (!PeekNamedPipe(ipc->pipe, NULL, 0, NULL, &avail, NULL)) {
            break;
        }
        if (avail >= sizeof(ipc_header_t)) {
            ready_avail = true;
            break;
        }
        Sleep(20);
    }

    if (!ready_avail) {
        CloseHandle(ipc->pipe);
        ipc->pipe = INVALID_HANDLE_VALUE;
        ipc->connected = false;
        return false;
    }

    ipc_header_t resp_header;
    if (!read_exact(ipc->pipe, &resp_header, sizeof(resp_header)) ||
        resp_header.length > DISCORD_IPC_MAX_FRAME ||
        resp_header.opcode != IPC_OPCODE_FRAME) {
        CloseHandle(ipc->pipe);
        ipc->pipe = INVALID_HANDLE_VALUE;
        ipc->connected = false;
        return false;
    }

    if (resp_header.length > 0) {
        char *resp_buf = (char *)malloc((size_t)resp_header.length + 1);
        if (!resp_buf || !read_exact(ipc->pipe, resp_buf, resp_header.length)) {
            free(resp_buf);
            CloseHandle(ipc->pipe);
            ipc->pipe = INVALID_HANDLE_VALUE;
            ipc->connected = false;
            return false;
        }
        resp_buf[resp_header.length] = '\0';
        free(resp_buf);
    }

    ipc->connected = true;
    return true;
}

void discord_ipc_disconnect(discord_ipc_t *ipc)
{
    if (!ipc) return;
    if (ipc->pipe != INVALID_HANDLE_VALUE) {
        write_frame(ipc->pipe, IPC_OPCODE_CLOSE, NULL, 0);
        CloseHandle(ipc->pipe);
        ipc->pipe = INVALID_HANDLE_VALUE;
    }
    ipc->connected = false;
}

bool discord_ipc_set_activity(discord_ipc_t *ipc, const discord_activity_t *activity)
{
    if (!ipc || !activity) return false;
    if (!ipc->connected) {
        if (!discord_ipc_connect(ipc)) return false;
    } else {
        discord_ipc_poll(ipc);
        if (!ipc->connected && !discord_ipc_connect(ipc)) return false;
    }

    char payload[8192];
    int len = discord_ipc_build_activity_payload(activity, (uint32_t)GetCurrentProcessId(),
                                                 ipc->nonce++, payload, sizeof(payload));
    if (len < 0 || (size_t)len >= sizeof(payload)) return false;

    if (!write_frame(ipc->pipe, IPC_OPCODE_FRAME, payload, (uint32_t)len)) {
        discord_ipc_disconnect(ipc);
        return false;
    }

    ipc->has_sent_activity = true;
    ipc->last_update_time = GetTickCount64();
    discord_ipc_poll(ipc);
    return true;
}

bool discord_ipc_clear_activity(discord_ipc_t *ipc)
{
    if (!ipc || !ipc->connected) return false;

    discord_ipc_poll(ipc);
    if (!ipc->connected) return false;

    char payload[512];
    int len = discord_ipc_build_clear_payload((uint32_t)GetCurrentProcessId(),
                                              ipc->nonce++, payload, sizeof(payload));
    if (len < 0 || (size_t)len >= sizeof(payload)) return false;

    if (!write_frame(ipc->pipe, IPC_OPCODE_FRAME, payload, (uint32_t)len)) {
        discord_ipc_disconnect(ipc);
        return false;
    }

    discord_ipc_poll(ipc);
    return true;
}

#else /* !_WIN32 (unit test builds on POSIX) */

void discord_ipc_poll(discord_ipc_t *ipc) { (void)ipc; }
bool discord_ipc_connect(discord_ipc_t *ipc) { (void)ipc; return false; }
void discord_ipc_disconnect(discord_ipc_t *ipc)
{
    if (!ipc) return;
    ipc->pipe = -1;
    ipc->connected = false;
}
bool discord_ipc_set_activity(discord_ipc_t *ipc, const discord_activity_t *activity)
{
    (void)ipc;
    (void)activity;
    return false;
}
bool discord_ipc_clear_activity(discord_ipc_t *ipc)
{
    (void)ipc;
    return false;
}

#endif /* _WIN32 */
