#ifndef GUI_START_MENU_H
#define GUI_START_MENU_H

#include <stdint.h>
#include "gui/gui.h"

void start_menu_init_for_user(const char* username);
void start_menu_toggle(void);
void start_menu_create(void);
void start_menu_close(void);
uint8_t start_menu_is_visible(void);
Window* start_menu_get_window(void);

void start_menu_render(void);
int  start_menu_handle_event(event_t* event);
int  start_menu_owns_window(Window* window);

#endif