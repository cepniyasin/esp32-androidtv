// Host-test stand-in for ESP-IDF's esp_log.h: logging is dropped.
#pragma once
#define ESP_LOGE(tag, ...) ((void)(tag))
#define ESP_LOGW(tag, ...) ((void)(tag))
