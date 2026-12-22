#include "samsung_tv.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "sdkconfig.h"
#include "store.h"

static const char *TAG = "samsung_tv";

// base64("ESP32 Remote") — the name shown on the TV's pairing prompt.
// Fixed and precomputed rather than encoded at runtime: no other value is
// ever needed, so pulling in a base64 encoder for one constant isn't
// worth it.
#define APP_NAME_B64 "RVNQMzIgUmVtb3Rl"

static esp_websocket_client_handle_t s_client;
static char s_uri[192];

static void handle_message(const char *data, int len)
{
    cJSON *root = cJSON_ParseWithLength(data, len);
    if (root == NULL) {
        return;
    }
    cJSON *event = cJSON_GetObjectItem(root, "event");
    if (cJSON_IsString(event) && strcmp(event->valuestring, "ms.channel.unauthorized") == 0) {
        ESP_LOGW(TAG, "Samsung TV: pairing not authorized (rejected or timed out on the TV)");
    } else if (cJSON_IsString(event) && strcmp(event->valuestring, "ms.channel.connect") == 0) {
        cJSON *data_obj = cJSON_GetObjectItem(root, "data");
        cJSON *token = cJSON_GetObjectItem(data_obj, "token");
        if (cJSON_IsString(token) && token->valuestring[0] != '\0') {
            store_set_samsung_token(token->valuestring);
            ESP_LOGI(TAG, "Samsung TV: paired, token saved");
        } else {
            ESP_LOGI(TAG, "Samsung TV: channel connected (no new token)");
        }
        g_samsung_status.connected = true;
    }
    cJSON_Delete(root);
}

static void ws_event_handler(void *arg, esp_event_base_t base, int32_t event_id, void *event_data)
{
    (void)arg;
    (void)base;
    esp_websocket_event_data_t *data = (esp_websocket_event_data_t *)event_data;
    switch (event_id) {
    case WEBSOCKET_EVENT_CONNECTED:
        ESP_LOGI(TAG, "Samsung TV: WebSocket connected; waiting for channel handshake "
                      "(approve the prompt on the TV if this is the first pairing)");
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "Samsung TV: WebSocket disconnected");
        g_samsung_status.connected = false;
        break;
    case WEBSOCKET_EVENT_DATA:
        // op_code 1 = text frame; ping/pong/close frames carry no JSON.
        if (data->op_code == 1 && data->data_len > 0) {
            handle_message(data->data_ptr, data->data_len);
        }
        break;
    case WEBSOCKET_EVENT_ERROR:
        ESP_LOGE(TAG, "Samsung TV: WebSocket error event");
        break;
    default:
        break;
    }
}

void samsung_tv_init(void)
{
    if (CONFIG_ATV_SAMSUNG_TV_IP[0] == '\0') {
        ESP_LOGI(TAG, "Samsung TV IP not configured; volume fallback disabled");
        return;
    }

    char token[SAMSUNG_TOKEN_MAX] = {0};
    store_get_samsung_token(token, sizeof(token));

    // Plain ws://:8001 gets an instant "ms.channel.unauthorized" with no
    // on-screen prompt on this TV (2020 Tizen firmware) — confirmed on
    // hardware. wss://:8002 is what actually triggers the pairing prompt;
    // the TV's cert is self-signed, so verification is skipped the same
    // way net_tls.c skips it for the Chromecast's cert.
    int n = snprintf(s_uri, sizeof(s_uri),
                     "wss://%s:8002/api/v2/channels/samsung.remote.control?name=" APP_NAME_B64,
                     CONFIG_ATV_SAMSUNG_TV_IP);
    if (token[0] != '\0' && n > 0 && (size_t)n < sizeof(s_uri)) {
        snprintf(s_uri + n, sizeof(s_uri) - (size_t)n, "&token=%s", token);
    }

    esp_websocket_client_config_t cfg = {
        .uri = s_uri,
        .transport = WEBSOCKET_TRANSPORT_OVER_SSL,
        .skip_cert_common_name_check = true,
    };
    s_client = esp_websocket_client_init(&cfg);
    if (s_client == NULL) {
        ESP_LOGE(TAG, "esp_websocket_client_init failed");
        return;
    }
    esp_websocket_register_events(s_client, WEBSOCKET_EVENT_CONNECTED, ws_event_handler, NULL);
    esp_websocket_register_events(s_client, WEBSOCKET_EVENT_DISCONNECTED, ws_event_handler, NULL);
    esp_websocket_register_events(s_client, WEBSOCKET_EVENT_DATA, ws_event_handler, NULL);
    esp_websocket_register_events(s_client, WEBSOCKET_EVENT_ERROR, ws_event_handler, NULL);

    esp_err_t err = esp_websocket_client_start(s_client);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_websocket_client_start failed: %s", esp_err_to_name(err));
        return;
    }
    // Never log s_uri: it carries the auth token, and logs are served to the
    // whole LAN at /api/logs.
    ESP_LOGI(TAG, "Samsung TV: connecting to wss://%s:8002 (%s)", CONFIG_ATV_SAMSUNG_TV_IP,
             token[0] ? "with saved token" : "no token yet, approve the prompt on the TV");
}

bool samsung_tv_send_key(const char *key_name)
{
    if (s_client == NULL || !g_samsung_status.connected) {
        return false;
    }
    char msg[192];
    int n = snprintf(msg, sizeof(msg),
                     "{\"method\":\"ms.remote.control\",\"params\":{\"Cmd\":\"Click\","
                     "\"DataOfCmd\":\"%s\",\"Option\":\"false\",\"TypeOfRemote\":\"SendRemoteKey\"}}",
                     key_name);
    if (n <= 0 || (size_t)n >= sizeof(msg)) {
        return false;
    }
    return esp_websocket_client_send_text(s_client, msg, n, pdMS_TO_TICKS(1000)) >= 0;
}

// Only [A-Za-z0-9._-]: app IDs are numeric ("111299001912") or Tizen
// package-style ("AprZAARz4r.Jellyfin"). Rejecting anything else keeps a
// user-supplied ID from breaking out of the JSON string or the REST path.
static bool app_id_ok(const char *id)
{
    size_t n = strlen(id);
    if (n == 0 || n > SAMSUNG_APP_ID_MAX) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = id[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

bool samsung_tv_launch_app(const char *app_id)
{
    if (s_client == NULL || !g_samsung_status.connected || !app_id_ok(app_id)) {
        return false;
    }
    // Same message as samsungtvws ChannelEmitCommand.launch_app() with its
    // default action_type DEEP_LINK (right for store apps, app_type 2).
    char msg[256];
    int n = snprintf(msg, sizeof(msg),
                     "{\"method\":\"ms.channel.emit\",\"params\":{\"event\":\"ed.apps.launch\","
                     "\"to\":\"host\",\"data\":{\"action_type\":\"DEEP_LINK\",\"appId\":\"%s\","
                     "\"metaTag\":\"\"}}}",
                     app_id);
    if (n <= 0 || (size_t)n >= sizeof(msg)) {
        return false;
    }
    return esp_websocket_client_send_text(s_client, msg, n, pdMS_TO_TICKS(1000)) >= 0;
}

// Tizen 5.x TVs (2020+, incl. the Q60T) no longer answer
// ed.installedApp.get (samsung-tv-ws-api issue #23), so instead each of
// these well-known IDs is probed with the TV's REST API: GET
// /api/v2/applications/<id> is 200 for an installed app, 404 otherwise.
// shortcut: hand-picked ID list, only partly verified (YouTube, Deezer,
// Spotify appear in samsung-tv-ws-api) — a wrong ID just 404s and is
// hidden; anything missing can still be typed as samsung:<id> in the
// editor. Revisit if a TV firmware brings back an app-list command.
static const struct {
    const char *name;
    const char *id;
} KNOWN_APPS[] = {
    {"Netflix", "3201907018807"},
    {"Netflix", "11101200001"},
    {"YouTube", "111299001912"},
    {"Prime Video", "3201910019365"},
    {"Prime Video", "3201512006785"},
    {"Disney+", "3201901017640"},
    {"Apple TV", "3201807016597"},
    {"Max", "3201601007230"},
    {"Spotify", "3201606009684"},
    {"Deezer", "3201608010191"},
    {"Plex", "3201512006963"},
    {"Twitch", "3202203026841"},
    {"Jellyfin", "AprZAARz4r.Jellyfin"},
};

char *samsung_tv_installed_apps_json(bool *needs_allow)
{
    *needs_allow = false;
    if (CONFIG_ATV_SAMSUNG_TV_IP[0] == '\0') {
        return NULL;
    }
    char url[128];
    snprintf(url, sizeof(url), "http://%s:8001/api/v2/", CONFIG_ATV_SAMSUNG_TV_IP);
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 2000,
    };
    esp_http_client_handle_t http = esp_http_client_init(&cfg);
    cJSON *root = cJSON_CreateObject();
    cJSON *apps = root ? cJSON_AddArrayToObject(root, "apps") : NULL;
    if (http == NULL || apps == NULL) {
        if (http) esp_http_client_cleanup(http);
        cJSON_Delete(root);
        return NULL;
    }

    const char *last_name = "";
    bool reachable = false;
    for (size_t i = 0; i < sizeof(KNOWN_APPS) / sizeof(KNOWN_APPS[0]); i++) {
        // Two IDs for one app (old/new store ID): first installed one wins.
        if (strcmp(KNOWN_APPS[i].name, last_name) == 0) {
            continue;
        }
        snprintf(url, sizeof(url), "http://%s:8001/api/v2/applications/%s",
                 CONFIG_ATV_SAMSUNG_TV_IP, KNOWN_APPS[i].id);
        esp_http_client_set_url(http, url);
        esp_err_t err = esp_http_client_perform(http);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Samsung TV: app probe failed: %s", esp_err_to_name(err));
            if (!reachable) {
                // Connected but no reply: the TV holds REST requests from a
                // not-yet-allowed device open while it shows its "Allow"
                // prompt (confirmed on the Q60T with curl). A connect
                // failure instead means the TV is off/unreachable. Either
                // way stop, so the httpd task isn't blocked for every ID.
                *needs_allow = (err != ESP_ERR_HTTP_CONNECT);
                break;
            }
            continue;
        }
        reachable = true;
        if (esp_http_client_get_status_code(http) == 200) {
            cJSON *o = cJSON_CreateObject();
            if (o == NULL) {
                break;
            }
            cJSON_AddStringToObject(o, "name", KNOWN_APPS[i].name);
            cJSON_AddStringToObject(o, "id", KNOWN_APPS[i].id);
            cJSON_AddItemToArray(apps, o);
            last_name = KNOWN_APPS[i].name;
        }
    }
    esp_http_client_cleanup(http);

    char *out = NULL;
    if (reachable) {
        out = cJSON_PrintUnformatted(root);
    }
    cJSON_Delete(root);
    return out;
}
