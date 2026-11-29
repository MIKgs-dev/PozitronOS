#ifndef SHUTDOWN_H
#define SHUTDOWN_H

#include "gui/gui.h"

#define SHUTDOWN_STATE_IDLE          0
#define SHUTDOWN_STATE_DIALOG        1
#define SHUTDOWN_STATE_CANCELING     2
#define SHUTDOWN_STATE_CONFIRMING    3
#define SHUTDOWN_STATE_PREPARING     4

void shutdown_dialog_callback(Widget* button, void* userdata);
void update_shutdown_animation(void);
void render_darken_effect(void);
void render_prepare_window(void);
uint8_t is_shutdown_mode_active(void);
Window* get_shutdown_dialog(void);
void force_reset_shutdown_state(void);

void shutdown_prepare_begin(void);
void shutdown_prepare_step(void);
uint8_t shutdown_is_preparing(void);

void shutdown_show_power_confirm(void);
void shutdown_show_reboot_confirm(void);

#endif