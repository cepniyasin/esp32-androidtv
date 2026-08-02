#include "remote.h"

#include <string.h>

#include "app_state.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "pb_decode.h"
#include "proto_frame.h"
#include "remotemessage.pb.h"

static const char *TAG = "remote";

// Feature bits from remote.py (Feature enum); we advertise everything we
// support and AND it with what the device reports in remote_configure.
#define FEAT_PING 1
#define FEAT_KEY 2
#define FEAT_POWER 32
#define FEAT_VOLUME 64
#define FEAT_APP_LINK 512
#define FEATURES_DEFAULT (FEAT_PING | FEAT_KEY | FEAT_POWER | FEAT_VOLUME | FEAT_APP_LINK)

// The reference assumes the server pings every 5 s and drops after 16 s of
// silence — but the Chromecast HD goes quiet for long stretches, so that
// rule kills healthy connections. Instead: after PING_PROBE_MS of silence
// send our own remote_ping_request, and only reconnect if the reply doesn't
// arrive within PING_REPLY_MS.
#define PING_PROBE_MS 10000
#define PING_REPLY_MS 5000
// Poll granularity for the key queue while waiting for TV messages.
#define POLL_TIMEOUT_MS 200

static const struct {
    const char *name;
    remote_RemoteKeyCode code;
} key_map[] = {
    {"DPAD_UP", remote_RemoteKeyCode_KEYCODE_DPAD_UP},
    {"DPAD_DOWN", remote_RemoteKeyCode_KEYCODE_DPAD_DOWN},
    {"DPAD_LEFT", remote_RemoteKeyCode_KEYCODE_DPAD_LEFT},
    {"DPAD_RIGHT", remote_RemoteKeyCode_KEYCODE_DPAD_RIGHT},
    {"DPAD_CENTER", remote_RemoteKeyCode_KEYCODE_DPAD_CENTER},
    {"BACK", remote_RemoteKeyCode_KEYCODE_BACK},
    {"HOME", remote_RemoteKeyCode_KEYCODE_HOME},
    {"POWER", remote_RemoteKeyCode_KEYCODE_POWER},
    {"VOLUME_UP", remote_RemoteKeyCode_KEYCODE_VOLUME_UP},
    {"VOLUME_DOWN", remote_RemoteKeyCode_KEYCODE_VOLUME_DOWN},
    {"VOLUME_MUTE", remote_RemoteKeyCode_KEYCODE_VOLUME_MUTE},
    {"MEDIA_PLAY_PAUSE", remote_RemoteKeyCode_KEYCODE_MEDIA_PLAY_PAUSE},
    {"SEARCH", remote_RemoteKeyCode_KEYCODE_SEARCH},
};

int remote_key_from_name(const char *name)
{
    if (strncmp(name, "KEYCODE_", 8) == 0) {
        name += 8;
    }
    for (size_t i = 0; i < sizeof(key_map) / sizeof(key_map[0]); i++) {
        if (strcmp(name, key_map[i].name) == 0) {
            return (int)key_map[i].code;
        }
    }
    return -1;
}

int remote_direction_from_name(const char *name)
{
    if (strcmp(name, "SHORT") == 0) return remote_RemoteDirection_SHORT;
    if (strcmp(name, "START_LONG") == 0) return remote_RemoteDirection_START_LONG;
    if (strcmp(name, "END_LONG") == 0) return remote_RemoteDirection_END_LONG;
    return -1;
}

// Reads for frame_recv once a frame has started: generous timeout, and
// hands back the first byte grabbed by the poll loop.
typedef struct {
    atv_tls_t *tls;
    bool have_first;
    uint8_t first;
} rx_ctx_t;

static int rx_read(void *ctx, uint8_t *buf, size_t len)
{
    rx_ctx_t *rx = ctx;
    if (rx->have_first) {
        rx->have_first = false;
        buf[0] = rx->first;
        return 1;
    }
    (void)len;
    return atv_tls_read(rx->tls, buf, len, 5000);
}

static int tls_write_adapter(void *ctx, const uint8_t *buf, size_t len)
{
    return atv_tls_write(ctx, buf, len);
}

static esp_err_t send_msg(atv_tls_t *tls, const remote_RemoteMessage *m)
{
    int r = frame_send(remote_RemoteMessage_fields, m, tls_write_adapter, tls);
    if (r != 0) {
        ESP_LOGE(TAG, "send failed (%d)", r);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t send_key(atv_tls_t *tls, const key_cmd_t *cmd)
{
    remote_RemoteMessage m = remote_RemoteMessage_init_zero;
    m.has_remote_key_inject = true;
    m.remote_key_inject.key_code = (remote_RemoteKeyCode)cmd->code;
    m.remote_key_inject.direction = (remote_RemoteDirection)cmd->direction;
    return send_msg(tls, &m);
}

// Builds a RemoteImeBatchEdit that types `text` into the TV's focused text
// field (search boxes, login forms). Mirrors androidtvremote2's send_text:
// insert=1, an ImeObject whose start/end are len(text)-1 and value is the
// string, using the ime/field counters the TV last handed us. Only text up
// to RemoteImeObject.value's capacity (see .options) is carried.
static esp_err_t send_text(atv_tls_t *tls, const char *text,
                           int ime_counter, int ime_field_counter)
{
    remote_RemoteMessage m = remote_RemoteMessage_init_zero;
    m.has_remote_ime_batch_edit = true;
    m.remote_ime_batch_edit.ime_counter = ime_counter;
    m.remote_ime_batch_edit.field_counter = ime_field_counter;
    m.remote_ime_batch_edit.edit_info_count = 1;
    remote_RemoteEditInfo *ei = &m.remote_ime_batch_edit.edit_info[0];
    ei->insert = 1;
    ei->has_text_field_status = true;
    int pos = (int)strlen(text) - 1;
    ei->text_field_status.start = pos;
    ei->text_field_status.end = pos;
    strlcpy(ei->text_field_status.value, text, sizeof(ei->text_field_status.value));
    return send_msg(tls, &m);
}

// Handles one message from the TV; fills reply and returns true if a reply
// should be sent. active_features is ANDed with the device's on configure.
// ime_counter/ime_field_counter track the values the TV stamps on its
// remote_ime_batch_edit updates; send_text echoes them back.
static bool handle_msg(const remote_RemoteMessage *in, remote_RemoteMessage *out,
                       int *active_features, int *ime_counter, int *ime_field_counter)
{
    if (in->has_remote_configure) {
        *active_features &= in->remote_configure.code1 ? in->remote_configure.code1
                                                       : FEATURES_DEFAULT;
        ESP_LOGI(TAG, "remote_configure from %s %s (features 0x%x)",
                 in->remote_configure.device_info.vendor,
                 in->remote_configure.device_info.model, (unsigned)*active_features);
        out->has_remote_configure = true;
        out->remote_configure.code1 = *active_features;
        out->remote_configure.has_device_info = true;
        out->remote_configure.device_info.unknown1 = 1;
        strcpy(out->remote_configure.device_info.unknown2, "1");
        strcpy(out->remote_configure.device_info.package_name, "atvremote");
        strcpy(out->remote_configure.device_info.app_version, "1.0.0");
        return true;
    }
    if (in->has_remote_set_active) {
        out->has_remote_set_active = true;
        out->remote_set_active.active = *active_features;
        return true;
    }
    if (in->has_remote_ping_request) {
        out->has_remote_ping_response = true;
        out->remote_ping_response.val1 = in->remote_ping_request.val1;
        return true;
    }
    if (in->has_remote_start) {
        // Not handshake-only: the reference (remote.py) updates is_on on
        // every remote_start, so the TV can push this again later if its
        // power state changes while the control channel stays up.
        ESP_LOGI(TAG, "remote_start (device is %s)",
                 in->remote_start.started ? "on" : "off");
        g_atv_status.power = in->remote_start.started ? ATV_POWER_ON : ATV_POWER_OFF;
        g_atv_status.connected = true;
        g_atv_status.state = ATV_STATE_CONNECTED;
        return false;
    }
    if (in->has_remote_ime_batch_edit) {
        // The TV owns these counters; remember its latest so our next
        // send_text is accepted against the current field (reference:
        // androidtvremote2 updates them the same way).
        *ime_counter = in->remote_ime_batch_edit.ime_counter;
        *ime_field_counter = in->remote_ime_batch_edit.field_counter;
        return false;
    }
    if (in->has_remote_set_volume_level) {
        g_atv_status.vol_level = in->remote_set_volume_level.volume_level;
        g_atv_status.vol_max = in->remote_set_volume_level.volume_max;
        g_atv_status.vol_muted = in->remote_set_volume_level.volume_muted;
        // Debug level: the TV streams these rapidly during a volume ramp.
        ESP_LOGD(TAG, "volume %d/%d%s", (int)in->remote_set_volume_level.volume_level,
                 (int)in->remote_set_volume_level.volume_max,
                 in->remote_set_volume_level.volume_muted ? " (muted)" : "");
        return false;
    }
    return false;
}

static esp_err_t send_ping_probe(atv_tls_t *tls)
{
    remote_RemoteMessage m = remote_RemoteMessage_init_zero;
    m.has_remote_ping_request = true;
    m.remote_ping_request.val1 = 1;
    return send_msg(tls, &m);
}

esp_err_t remote_session(atv_tls_t *tls)
{
    int active_features = FEATURES_DEFAULT;
    // Reset per connection: the TV re-establishes IME state on each control
    // session, so a stale counter from a previous connection would be wrong.
    int ime_counter = 0;
    int ime_field_counter = 0;
    int64_t last_rx_us = esp_timer_get_time();
    bool probe_outstanding = false;
    int64_t probe_sent_us = 0;
    uint8_t buf[FRAME_MAX_MSG];

    while (true) {
        // Poll for the first byte of a frame so the key queue stays serviced.
        uint8_t first;
        int r = atv_tls_read(tls, &first, 1, POLL_TIMEOUT_MS);
        if (r == MBEDTLS_ERR_SSL_TIMEOUT) {
            key_cmd_t cmd;
            while (g_key_queue && xQueueReceive(g_key_queue, &cmd, 0) == pdTRUE) {
                if (send_key(tls, &cmd) != ESP_OK) {
                    // Put the command back so it survives the reconnect
                    // instead of a press silently vanishing.
                    xQueueSendToFront(g_key_queue, &cmd, 0);
                    return ESP_FAIL;
                }
                // The TV closes the session when key events arrive
                // back-to-back faster than a human remote could send them.
                vTaskDelay(pdMS_TO_TICKS(50));
            }
            char link[APP_LINK_MAX];
            while (g_app_queue && xQueueReceive(g_app_queue, link, 0) == pdTRUE) {
                remote_RemoteMessage m = remote_RemoteMessage_init_zero;
                m.has_remote_app_link_launch_request = true;
                strlcpy(m.remote_app_link_launch_request.app_link, link,
                        sizeof(m.remote_app_link_launch_request.app_link));
                ESP_LOGI(TAG, "launching app link: %s", link);
                if (send_msg(tls, &m) != ESP_OK) {
                    xQueueSendToFront(g_app_queue, link, 0);
                    return ESP_FAIL;
                }
            }
            char text[TEXT_MAX];
            while (g_text_queue && xQueueReceive(g_text_queue, text, 0) == pdTRUE) {
                ESP_LOGI(TAG, "typing text (%d chars)", (int)strlen(text));
                if (send_text(tls, text, ime_counter, ime_field_counter) != ESP_OK) {
                    xQueueSendToFront(g_text_queue, text, 0);
                    return ESP_FAIL;
                }
            }
            int64_t now = esp_timer_get_time();
            if (probe_outstanding) {
                if ((now - probe_sent_us) / 1000 > PING_REPLY_MS) {
                    ESP_LOGW(TAG, "Ping probe unanswered; reconnecting");
                    return ESP_ERR_TIMEOUT;
                }
            } else if ((now - last_rx_us) / 1000 > PING_PROBE_MS) {
                if (send_ping_probe(tls) != ESP_OK) {
                    return ESP_FAIL;
                }
                probe_outstanding = true;
                probe_sent_us = now;
            }
            continue;
        }
        if (r <= 0) {
            ESP_LOGW(TAG, "Connection closed/error (%d)", r);
            return ESP_FAIL;
        }

        rx_ctx_t rx = {.tls = tls, .have_first = true, .first = first};
        int len = frame_recv(buf, sizeof(buf), rx_read, &rx);
        if (len < 0) {
            ESP_LOGW(TAG, "frame_recv failed (%d)", len);
            return ESP_FAIL;
        }
        last_rx_us = esp_timer_get_time();
        probe_outstanding = false;  // any traffic proves liveness

        remote_RemoteMessage in = remote_RemoteMessage_init_zero;
        pb_istream_t is = pb_istream_from_buffer(buf, (size_t)len);
        if (!pb_decode(&is, remote_RemoteMessage_fields, &in)) {
            ESP_LOGW(TAG, "decode failed: %s (len %d) — skipping", PB_GET_ERROR(&is), len);
            continue;
        }
        remote_RemoteMessage out = remote_RemoteMessage_init_zero;
        if (handle_msg(&in, &out, &active_features, &ime_counter, &ime_field_counter)) {
            if (send_msg(tls, &out) != ESP_OK) {
                return ESP_FAIL;
            }
        }
    }
}
