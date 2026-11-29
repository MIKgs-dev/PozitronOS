#ifndef KERNEL_SESSION_H
#define KERNEL_SESSION_H

#include <stdint.h>

void session_init(void);
void session_request_logout(void);
int  session_is_logout_requested(void);
void session_clear_logout_request(void);

#endif