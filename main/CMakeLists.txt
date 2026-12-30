idf_component_register(
    SRCS "main.c"
         "wifi.c"
         "net_tls.c"
         "proto_frame.c"
         "webserver.c"
         "app_state.c"
         "logbuf.c"
         "pairing.c"
         "store.c"
         "shortcuts.c"
         "remote.c"
         "samsung_tv.c"
         "proto_gen/polo.pb.c"
         "proto_gen/remotemessage.pb.c"
         "proto_gen/appshortcuts.pb.c"
    INCLUDE_DIRS "." "proto_gen"
    PRIV_REQUIRES nvs_flash esp_wifi nanopb mbedtls esp_http_server esp_http_client json esp_websocket_client
    EMBED_TXTFILES "../certs/client.pem" "../certs/client.key" "../web/index.html"
    EMBED_FILES "../web/icon-192.png" "../web/icon-512.png" "../web/apple-touch-icon.png"
)
# EMBED_TXTFILES must be paired with board_build.embed_txtfiles in
# platformio.ini: the PlatformIO builder generates the .S files this
# CMake rule compiles.
