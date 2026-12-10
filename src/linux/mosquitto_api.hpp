#pragma once

#if __has_include(<mosquitto.h>)
#include <mosquitto.h>
#else
// The libmosquitto 2.x Linux ABI for installations with the runtime package only.
extern "C" {
struct mosquitto;
struct mosquitto_message {
    int mid;
    char* topic;
    void* payload;
    int payloadlen;
    int qos;
    bool retain;
};
int mosquitto_lib_init();
int mosquitto_lib_cleanup();
mosquitto* mosquitto_new(const char*, bool, void*);
void mosquitto_destroy(mosquitto*);
int mosquitto_username_pw_set(mosquitto*, const char*, const char*);
int mosquitto_tls_set(mosquitto*, const char*, const char*, const char*, const char*,
                      int (*)(char*, int, int, void*));
int mosquitto_connect(mosquitto*, const char*, int, int);
int mosquitto_disconnect(mosquitto*);
int mosquitto_loop(mosquitto*, int, int);
int mosquitto_subscribe(mosquitto*, int*, const char*, int);
const char* mosquitto_strerror(int);
void mosquitto_connect_callback_set(mosquitto*, void (*)(mosquitto*, void*, int));
void mosquitto_subscribe_callback_set(mosquitto*, void (*)(mosquitto*, void*, int, int, const int*));
void mosquitto_message_callback_set(mosquitto*, void (*)(mosquitto*, void*, const mosquitto_message*));
}
#endif
