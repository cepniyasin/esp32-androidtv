#pragma once

#include <stdbool.h>

// Fallback volume control that talks directly to a Samsung Tizen TV over
// its own local WebSocket remote API, used only because the Chromecast
// reports it cannot control volume on this hardware (see CLAUDE.md,
// "Samsung TV fallback (volume)"). No-ops entirely if
// CONFIG_ATV_SAMSUNG_TV_IP is empty.

// Starts the (auto-reconnecting) WebSocket connection. Call once, after
// wifi_connect() has brought up the default event loop.
void samsung_tv_init(void);

// Sends one Click of key_name (e.g. "KEY_VOLUP", "KEY_VOLDOWN",
// "KEY_MUTE"). Returns false if not currently connected.
bool samsung_tv_send_key(const char *key_name);

// Longest app ID accepted by samsung_tv_launch_app().
#define SAMSUNG_APP_ID_MAX 64

// Launches an installed app by its Samsung app ID (e.g. "111299001912" =
// YouTube) over the WebSocket. Returns false if not connected or the ID
// has characters outside [A-Za-z0-9._-].
bool samsung_tv_launch_app(const char *app_id);

// Probes a built-in list of popular app IDs against the TV's REST API
// (http://<ip>:8001) and returns {"apps":[{"name":..,"id":..},...]} for the
// installed ones, or NULL if the TV is unreachable / not configured.
// On NULL, *needs_allow is true if the TV accepted the connection but didn't
// answer, which is what it does while showing its "Allow this device?"
// prompt. Blocks for up to a few seconds. Caller frees with cJSON_free().
char *samsung_tv_installed_apps_json(bool *needs_allow);
