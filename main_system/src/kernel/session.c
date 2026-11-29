#include "kernel/session.h"

static volatile uint8_t g_logout_requested = 0;

void session_init(void) {
    g_logout_requested = 0;
}

void session_request_logout(void) {
    g_logout_requested = 1;
}

int session_is_logout_requested(void) {
    return (int)g_logout_requested;
}

void session_clear_logout_request(void) {
    g_logout_requested = 0;
}