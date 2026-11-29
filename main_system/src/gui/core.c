#include "gui/gui.h"
#include "drivers/serial.h"
#include "drivers/vesa.h"
#include "kernel/memory.h"
#include "gui/shutdown.h"
#include "drivers/timer.h"
#include "lib/string.h"
#include "drivers/mouse.h"
#include "kernel/lang.h"
#include "gui/font.h"
#include "kernel/keymap.h"
#include "drivers/keyboard.h"

struct GUI_State gui_state;

static int32_t last_mouse_x = 0;
static int32_t last_mouse_y = 0;

static int32_t g_overlay_prev_x = -1;
static int32_t g_overlay_prev_y = -1;
static uint32_t g_overlay_prev_w = 0;
static uint32_t g_overlay_prev_h = 0;

extern uint8_t taskbar_disabled;

void gui_register_window(Window* window) {
    if (!window || window->id == 0) return;
    uint32_t index = window->id % WINDOW_REGISTRY_SIZE;
    gui_state.window_registry[index] = window;
}

void gui_unregister_window(uint32_t window_id) {
    if (window_id == 0) return;
    uint32_t index = window_id % WINDOW_REGISTRY_SIZE;
    gui_state.window_registry[index] = NULL;
}

Window* gui_get_window_by_id(uint32_t id) {
    if (id == 0) return NULL;
    uint32_t index = id % WINDOW_REGISTRY_SIZE;
    Window* win = gui_state.window_registry[index];
    return (win && win->id == id) ? win : NULL;
}

Widget* gui_get_widget_by_id(uint32_t id) {
    Window* win = gui_state.first_window;
    while (win) {
        Widget* widget = win->first_widget;
        while (widget) {
            if (widget->id == id) return widget;
            widget = widget->next;
        }
        win = win->next;
    }
    return NULL;
}

extern uint32_t stack_guard;

void gui_set_focus(Widget* widget) {
    if (!gui_state.initialized) return;
    if (gui_state.focus_widget == widget) return;

    if (gui_state.focus_widget && IS_VALID_WINDOW_PTR(gui_state.focus_widget->parent_window)) {
        gui_state.focus_widget->focused = 0;
        gui_state.focus_widget->state = STATE_NORMAL;
        gui_state.focus_widget->needs_redraw = 1;
        if (gui_state.focus_widget->on_blur) gui_state.focus_widget->on_blur(gui_state.focus_widget);
    }

    gui_state.focus_widget = widget;

    if (widget) {
        widget->focused = 1;
        widget->state = STATE_FOCUSED;
        widget->needs_redraw = 1;
        if (widget->parent_window && IS_VALID_WINDOW_PTR(widget->parent_window))
            widget->parent_window->focused_widget = widget;
        if (widget->on_focus) widget->on_focus(widget);

        event_t focus_event;
        focus_event.type = EVENT_FOCUS_CHANGE;
        focus_event.data1 = (uint32_t)widget;
        focus_event.data2 = 0;
        event_post(focus_event);
    }
}

void gui_clear_focus(void) { gui_set_focus(NULL); }
Widget* gui_get_focused_widget(void) { return gui_state.focus_widget; }

static void build_focus_chain(Window* window, Widget** chain, uint32_t* count) {
    if (!window || !chain || !count) return;
    Widget* widget = window->first_widget;
    while (widget && *count < 64) {
        if (widget->visible && widget->enabled && widget->can_focus) {
            chain[*count] = widget;
            (*count)++;
        }
        widget = widget->next;
    }
}

void gui_focus_next(void) {
    if (!gui_state.initialized) return;
    Widget* focus_chain[64];
    uint32_t focus_count = 0;
    Window* window = gui_state.first_window;
    while (window) {
        if (IS_VALID_WINDOW_PTR(window) && window->visible && !window->minimized)
            build_focus_chain(window, focus_chain, &focus_count);
        window = window->next;
    }
    if (focus_count == 0) return;
    uint32_t current_index = 0;
    if (gui_state.focus_widget) {
        for (uint32_t i = 0; i < focus_count; i++) {
            if (focus_chain[i] == gui_state.focus_widget) { current_index = i; break; }
        }
    }
    gui_set_focus(focus_chain[(current_index + 1) % focus_count]);
}

void gui_focus_prev(void) {
    if (!gui_state.initialized) return;
    Widget* focus_chain[64];
    uint32_t focus_count = 0;
    Window* window = gui_state.first_window;
    while (window) {
        if (IS_VALID_WINDOW_PTR(window) && window->visible && !window->minimized)
            build_focus_chain(window, focus_chain, &focus_count);
        window = window->next;
    }
    if (focus_count == 0) return;
    uint32_t current_index = 0;
    if (gui_state.focus_widget) {
        for (uint32_t i = 0; i < focus_count; i++) {
            if (focus_chain[i] == gui_state.focus_widget) { current_index = i; break; }
        }
    }
    uint32_t prev_index = (current_index == 0) ? focus_count - 1 : current_index - 1;
    gui_set_focus(focus_chain[prev_index]);
}

static uint8_t point_in_rect_static(int32_t px, int32_t py, int32_t x, int32_t y,
                                   uint32_t w, uint32_t h) {
    return (px >= x && px < x + (int32_t)w && py >= y && py < y + (int32_t)h);
}

void gui_init(uint32_t screen_width, uint32_t screen_height) {
    if (gui_state.initialized) return;
    gui_state.screen_width = screen_width;
    gui_state.screen_height = screen_height;
    gui_state.first_window = NULL;
    gui_state.last_window = NULL;
    gui_state.focused_window = NULL;
    gui_state.dragging_window = NULL;
    gui_state.window_count = 0;
    gui_state.next_window_id = 1;
    gui_state.next_widget_id = 1;
    gui_state.initialized = 1;
    gui_state.debug_mode = 0;
    gui_state.focus_widget = NULL;
    gui_state.focus_chain_index = 0;
    for (uint32_t i = 0; i < WINDOW_REGISTRY_SIZE; i++) gui_state.window_registry[i] = NULL;
    serial_puts("[GUI] Initialized\n");
}

void gui_shutdown(void) {
    if (!gui_state.initialized) return;
    Window* window = gui_state.first_window;
    while (window) {
        Window* next = window->next;
        if (IS_VALID_WINDOW_PTR(window)) wm_destroy_window(window);
        window = next;
    }
    gui_state.initialized = 0;
}

static void handle_input_special_key(Widget* input, uint8_t key, uint8_t modifiers) {
    if (!input || input->type != WIDGET_INPUT) return;
    InputData* data = (InputData*)input->data;
    if (!data) return;

    uint8_t shift = modifiers & 0x01;
    uint8_t ctrl = modifiers & 0x02;
    uint32_t len = gui_strlen(data->buffer);

    switch (key) {
        case 0x0E:
            wg_input_backspace(input);
            if (!shift && !ctrl) {
                data->selection_start = data->cursor_pos;
                data->selection_end = data->cursor_pos;
            }
            break;
        case 0x53:
            wg_input_delete_char(input);
            if (!shift && !ctrl) {
                data->selection_start = data->cursor_pos;
                data->selection_end = data->cursor_pos;
            }
            break;
        case 0x4B:
            if (!shift && !ctrl) {
                wg_input_cursor_left(input);
                data->selection_start = data->cursor_pos;
                data->selection_end = data->cursor_pos;
            } else if (shift && !ctrl) {
                if (data->cursor_pos > 0) {
                    data->cursor_pos--;
                    data->selection_end = data->cursor_pos;
                }
            } else {
                wg_input_cursor_left(input);
                data->selection_start = data->cursor_pos;
                data->selection_end = data->cursor_pos;
            }
            break;
        case 0x4D:
            if (!shift && !ctrl) {
                wg_input_cursor_right(input);
                data->selection_start = data->cursor_pos;
                data->selection_end = data->cursor_pos;
            } else if (shift && !ctrl) {
                if (data->cursor_pos < len) {
                    data->cursor_pos++;
                    data->selection_end = data->cursor_pos;
                }
            } else {
                wg_input_cursor_right(input);
                data->selection_start = data->cursor_pos;
                data->selection_end = data->cursor_pos;
            }
            break;
        case 0x47:
            if (!shift && !ctrl) {
                data->cursor_pos = 0;
                data->selection_start = 0;
                data->selection_end = 0;
                data->scroll_offset = 0;
            } else if (shift) {
                data->cursor_pos = 0;
                data->selection_end = 0;
            }
            break;
        case 0x4F:
            if (!shift && !ctrl) {
                data->cursor_pos = len;
                data->selection_start = len;
                data->selection_end = len;
            } else if (shift) {
                data->cursor_pos = len;
                data->selection_end = len;
            }
            break;
        default:
            return;
    }
    input->needs_redraw = 1;
}

static int text_offset_px(const char* text, uint32_t byte_limit, uint32_t byte_pos,
                          pfont_t* pf) {
    if (byte_pos == 0) return 0;
    if (byte_pos > byte_limit) byte_pos = byte_limit;
    char buf[256];
    if (byte_pos >= sizeof(buf)) byte_pos = sizeof(buf) - 1;
    for (uint32_t i = 0; i < byte_pos; i++) buf[i] = text[i];
    buf[byte_pos] = '\0';
    return font_measure_text(pf, buf);
}

static uint32_t x_to_char_pos(const char* text, uint32_t text_len_bytes,
                              int mx_rel, pfont_t* pf) {
    if (mx_rel <= 0) return 0;
    const char* p = text;
    uint32_t byte_pos = 0;
    int acc = 0;
    while (*p && byte_pos < text_len_bytes) {
        int clen = 0;
        gui_utf8_decode(p, &clen);
        if (clen <= 0) clen = 1;
        char tmp[8];
        int n = 0;
        for (int i = 0; i < clen && n < 7; i++) tmp[n++] = p[i];
        tmp[n] = '\0';
        int cw = font_measure_text(pf, tmp);
        if (mx_rel < acc + cw / 2) return byte_pos;
        acc += cw;
        byte_pos += (uint32_t)clen;
        p += clen;
        if (mx_rel < acc) return byte_pos;
    }
    return byte_pos;
}

static void handle_input_mouse_click(Widget* input, int32_t mx, int32_t my, uint8_t shift) {
    if (!input || input->type != WIDGET_INPUT || !input->data) return;
    (void)my;
    InputData* data = (InputData*)input->data;

    pfont_t* pf = (pfont_t*)font_active_for_size(16);
    if (!pf) pf = (pfont_t*)font_active_for_size(12);
    if (!pf) return;

    int32_t text_x = input->x + 4;
    int32_t click_px = mx - text_x;
    if (click_px < 0) click_px = 0;

    uint32_t text_len = (uint32_t)strlen(data->buffer);
    uint32_t scroll_byte = gui_utf8_byte_offset(data->buffer, data->scroll_offset);
    uint32_t prefix_px = (uint32_t)text_offset_px(data->buffer, text_len, scroll_byte, pf);
    int click_in_full = click_px + (int)prefix_px;

    uint32_t byte_pos = x_to_char_pos(data->buffer, text_len, click_in_full, pf);
    uint32_t cp_pos = gui_utf8_count_prefix(data->buffer, byte_pos);
    if (cp_pos < data->scroll_offset) cp_pos = data->scroll_offset;

    uint32_t cursor_byte = gui_utf8_byte_offset(data->buffer, cp_pos);
    if (cursor_byte > text_len) cursor_byte = text_len;

    if (!shift) {
        data->cursor_pos = cursor_byte;
        data->selection_start = cursor_byte;
        data->selection_end = cursor_byte;
    } else {
        data->cursor_pos = cursor_byte;
        data->selection_end = cursor_byte;
    }

    if (cp_pos < data->scroll_offset) data->scroll_offset = cp_pos;

    input->needs_redraw = 1;
}

static void handle_input_mouse_drag(Widget* input, int32_t mx, int32_t my) {
    if (!input || input->type != WIDGET_INPUT || !input->data) return;
    (void)my;
    InputData* data = (InputData*)input->data;

    pfont_t* pf = (pfont_t*)font_active_for_size(16);
    if (!pf) pf = (pfont_t*)font_active_for_size(12);
    if (!pf) return;

    int32_t text_x = input->x + 4;
    int32_t drag_px = mx - text_x;
    if (drag_px < 0) drag_px = 0;

    uint32_t text_len = (uint32_t)strlen(data->buffer);
    uint32_t scroll_byte = gui_utf8_byte_offset(data->buffer, data->scroll_offset);
    uint32_t prefix_px = (uint32_t)text_offset_px(data->buffer, text_len, scroll_byte, pf);
    int drag_in_full = drag_px + (int)prefix_px;

    uint32_t byte_pos = x_to_char_pos(data->buffer, text_len, drag_in_full, pf);
    uint32_t cp_pos = gui_utf8_count_prefix(data->buffer, byte_pos);
    if (cp_pos < data->scroll_offset) cp_pos = data->scroll_offset;

    uint32_t cursor_byte = gui_utf8_byte_offset(data->buffer, cp_pos);
    if (cursor_byte > text_len) cursor_byte = text_len;

    data->cursor_pos = cursor_byte;
    data->selection_end = cursor_byte;

    input->needs_redraw = 1;
}

void gui_handle_event(event_t* event) {
    if (!gui_state.initialized || !event) return;

    if (event->type == EVENT_LAYOUT_CHANGE) {
        gui_force_redraw();
        return;
    }

    int32_t mx = (int32_t)event->data1;
    int32_t my = (int32_t)(event->data2 & 0xFFFF);
    uint32_t button = (event->data2 >> 16) & 0xFF;
    uint8_t shift = (event->data2 & 0x01) ? 1 : 0;

    if (is_shutdown_mode_active()) {
        Window* sd = get_shutdown_dialog();
        if (sd && IS_VALID_WINDOW_PTR(sd)) {
            uint8_t inside = point_in_rect_static(mx, my, sd->x, sd->y, sd->width, sd->height);
            if (inside) {
                int32_t wx = mx - sd->x;
                int32_t wy = my - sd->y;
                Widget* w = sd->first_widget;
                while (w) {
                    int32_t wrx = w->x - sd->x;
                    int32_t wry = w->y - sd->y;
                    uint8_t over = (w->visible && w->enabled &&
                                    point_in_rect_static(wx, wy, wrx, wry, w->width, w->height));
                    if (event->type == EVENT_MOUSE_MOVE) {
                        if (over) { if (w->state != STATE_HOVER && w->state != STATE_PRESSED) { w->state = STATE_HOVER; w->needs_redraw = 1; sd->needs_redraw = 1; } }
                        else { if (w->state == STATE_HOVER) { w->state = STATE_NORMAL; w->needs_redraw = 1; sd->needs_redraw = 1; } }
                    } else if (event->type == EVENT_MOUSE_CLICK && button == 0) {
                        if (over) {
                            w->state = STATE_PRESSED;
                            w->needs_redraw = 1;
                            sd->needs_redraw = 1;
                            if (w->on_click) w->on_click(w, w->userdata);
                            return;
                        }
                    } else if (event->type == EVENT_MOUSE_RELEASE && button == 0) {
                        if (w->state == STATE_PRESSED) { w->state = STATE_NORMAL; w->needs_redraw = 1; sd->needs_redraw = 1; }
                    }
                    w = w->next;
                }
                return;
            }
        }
        return;
    }

    if (event->type == EVENT_KEY_PRESS) {
        uint8_t key = event->data1;
        uint8_t modifiers = event->data2;

        Window* focused_win = wm_get_focused_window();
        if (focused_win && focused_win->input_enabled) {
            input_event_t ie;
            ie.type = POZ_EVENT_KEY_DOWN;
            ie.window_id = focused_win->id;
            ie.timestamp = event->timestamp;
            ie.key.scancode = event->key.scancode;
            ie.key.codepoint = event->key.codepoint;
            ie.key.modifiers = event->key.modifiers;

            wm_push_input_event(focused_win, ie);
        }

        if (gui_state.focus_widget && gui_state.focus_widget->handle_event)
            gui_state.focus_widget->handle_event(gui_state.focus_widget, event);

        switch (key) {
            case 0x3E:
                if ((modifiers & 0x04) && gui_state.focused_window &&
                    IS_VALID_WINDOW_PTR(gui_state.focused_window) &&
                    gui_state.focused_window->closable) {
                    wm_request_close(gui_state.focused_window);
                    return;
                }
                break;
            case 0x57:
                if (gui_state.focused_window && IS_VALID_WINDOW_PTR(gui_state.focused_window) &&
                    gui_state.focused_window->maximizable) {
                    if (gui_state.focused_window->maximized) wm_restore_window(gui_state.focused_window);
                    else wm_maximize_window(gui_state.focused_window);
                }
                break;
            case 0x0F:
                if (modifiers & 0x02) gui_focus_prev();
                else gui_focus_next();
                break;
            default:
                if (gui_state.focus_widget && gui_state.focus_widget->type == WIDGET_INPUT)
                    handle_input_special_key(gui_state.focus_widget, key, modifiers);
                break;
        }
        return;
    }

    if (event->type == EVENT_TEXT_INPUT) {
        if (gui_state.focus_widget && gui_state.focus_widget->type == WIDGET_INPUT) {
            uint32_t cp = event->data1;
            if (cp >= 0x20 && cp != 0x7F) {
                InputData* input = (InputData*)gui_state.focus_widget->data;
                if (input && input->buffer) {
                    if (input->buffer[0] != '\0' &&
                        strcmp(input->buffer, "Type here...") == 0) {
                        input->buffer[0] = '\0';
                        input->cursor_pos = 0;
                        input->selection_start = 0;
                        input->selection_end = 0;
                    }
                }
                wg_input_insert_codepoint(gui_state.focus_widget, cp);
            }
        }
        return;
    }

    if (gui_state.dragging_window) {
        Window* window = gui_state.dragging_window;
        if (!IS_VALID_WINDOW_PTR(window)) { gui_state.dragging_window = NULL; return; }
        if (event->type == EVENT_MOUSE_MOVE) {
            if (window->maximized) { gui_state.dragging_window = NULL; return; }
            int32_t nx = mx - window->drag_offset_x;
            int32_t ny = my - window->drag_offset_y;
            wm_move_window(window, nx, ny);
            window->needs_redraw = 1;
        } else if (event->type == EVENT_MOUSE_RELEASE && button == 0) {
            gui_state.dragging_window = NULL;
        }
        return;
    }

    Window* focused = wm_get_focused_window();
    if (focused && focused->resizing && focused->resizable) {
        if (event->type == EVENT_MOUSE_MOVE) wm_do_resize(focused, mx, my);
        else if (event->type == EVENT_MOUSE_RELEASE && button == 0) wm_end_resize(focused);
        return;
    }

    if (my >= (int32_t)(gui_state.screen_height - TASKBAR_HEIGHT)) {
        taskbar_handle_event(event);
        vesa_mark_dirty(0, gui_state.screen_height - TASKBAR_HEIGHT,
                        gui_state.screen_width, TASKBAR_HEIGHT);
        return;
    }

    if (start_menu_is_visible()) {
        if (start_menu_handle_event(event)) return;
    }

    if (event->type == EVENT_MOUSE_CLICK && button == 0) {
        Window* pre_win = wm_find_window_at(mx, my);
        if (pre_win && IS_VALID_WINDOW_PTR(pre_win) && pre_win->open_dropdown_id != 0) {
            uint32_t open_id = pre_win->open_dropdown_id;
            Widget* od = wg_dropdown_open_widget(pre_win);
            if (od && od->id == open_id) {
                if (wg_dropdown_select_at_pos(od, mx, my)) {
                    return;
                }
                DropdownData* dd = (DropdownData*)od->data;
                uint32_t rh = od->height;
                uint32_t vis = (dd && dd->list) ? dd->list->visible_items : 1;
                if (vis == 0) vis = 1;
                int32_t lx = od->x;
                int32_t ly = od->y + od->height + 1;
                int32_t lw = od->width;
                int32_t lh_total = (int32_t)(rh * vis);
                uint8_t inside_list = (mx >= lx && mx < lx + lw &&
                                       my >= ly && my < ly + lh_total) ? 1 : 0;
                uint8_t inside_header = point_in_rect_static(mx, my, od->x, od->y, od->width, od->height);
                if (!inside_list && !inside_header) {
                    wg_dropdown_close(pre_win);
                }
            }
        }

        Window* mouse_win = wm_find_window_at(mx, my);
        if (mouse_win && mouse_win->input_enabled) {
            input_event_t ie;
            ie.type = POZ_EVENT_MOUSE_BUTTON;
            ie.window_id = mouse_win->id;
            ie.timestamp = event->timestamp;
            ie.mouse.x = mx - mouse_win->x;
            ie.mouse.y = my - mouse_win->y - (int32_t)mouse_win->title_height;
            ie.mouse.delta_x = 0;
            ie.mouse.delta_y = 0;
            ie.mouse.buttons = button + 1;
            ie.mouse.wheel = 0;
            wm_push_input_event(mouse_win, ie);
        }

        Window* window = wm_find_window_at(mx, my);
        if (window && IS_VALID_WINDOW_PTR(window)) {
            wm_focus_window(window);
            uint8_t widget_clicked = 0;
            Widget* widget = window->first_widget;
            while (widget) {
                if (widget->visible && widget->enabled &&
                    point_in_rect_static(mx, my, widget->x, widget->y, widget->width, widget->height)) {
                    widget_clicked = 1;
                    if (widget->can_focus) gui_set_focus(widget);
                    widget->state = STATE_PRESSED;
                    widget->needs_redraw = 1;
                    window->needs_redraw = 1;

                    if (widget->type == WIDGET_INPUT) {
                        handle_input_mouse_click(widget, mx, my, shift);
                        widget->dragging = 1;
                    } else if (widget->type == WIDGET_CHECKBOX && widget->data) {
                        uint8_t* checked = (uint8_t*)widget->data;
                        *checked = !(*checked);
                        if (widget->on_change) widget->on_change(widget, widget->userdata);
                    } else if (widget->type == WIDGET_SLIDER && widget->data) {
                        widget->dragging = 1;
                        uint32_t* data = (uint32_t*)widget->data;
                        uint32_t mn = data[0], mx2 = data[1];
                        if (mx2 > mn) {
                            int32_t rel = mx - widget->x;
                            if (rel < 0) rel = 0;
                            if (rel > (int32_t)widget->width) rel = widget->width;
                            uint32_t v = mn + (rel * (mx2 - mn)) / widget->width;
                            if (v < mn) v = mn;
                            if (v > mx2) v = mx2;
                            data[2] = v;
                            if (widget->on_change) widget->on_change(widget, widget->userdata);
                        }
                    } else if (widget->type == WIDGET_DROPDOWN && widget->data) {
                        DropdownData* dd = (DropdownData*)widget->data;
                        if (window->open_dropdown_id != widget->id) {
                            if (window->open_dropdown_id != 0) {
                                wg_dropdown_close(window);
                            }
                            dd->expanded = 1;
                            window->open_dropdown_id = widget->id;
                            window->dropdown_hover_index = -1;
                        } else {
                            dd->expanded = 0;
                            window->open_dropdown_id = 0;
                            window->dropdown_hover_index = -1;
                        }
                        widget->needs_redraw = 1;
                        window->needs_redraw = 1;
                        if (widget->on_click) widget->on_click(widget, widget->userdata);
                    } else if (widget->type == WIDGET_LIST && widget->data) {
                        ListData* list = (ListData*)widget->data;
                        int32_t rel_y = my - widget->y - 20;
                        if (rel_y >= 0 && rel_y < (int32_t)(list->visible_items * 20)) {
                            uint32_t idx = list->scroll_offset + rel_y / 20;
                            if (idx < list->item_count) {
                                list->selected_index = idx;
                                if (widget->on_change) widget->on_change(widget, widget->userdata);
                            }
                        }
                    } else if (widget->type == WIDGET_SCROLLBAR && widget->data) {
                        ScrollbarData* sb = (ScrollbarData*)widget->data;
                        if (sb->vertical) {
                            int32_t hy = widget->y + 16;
                            int32_t hh = 20;
                            if (my < widget->y + 16) {
                                uint32_t nv = sb->value - sb->page_size;
                                if (nv < sb->min) nv = sb->min;
                                sb->value = nv;
                                if (widget->on_change) widget->on_change(widget, widget->userdata);
                            } else if (my >= widget->y + (int32_t)widget->height - 16) {
                                uint32_t nv = sb->value + sb->page_size;
                                if (nv > sb->max) nv = sb->max;
                                sb->value = nv;
                                if (widget->on_change) widget->on_change(widget, widget->userdata);
                            } else if (my >= hy && my < hy + hh) {
                                sb->dragging = 1;
                                sb->drag_start_pos = my;
                                sb->drag_start_value = sb->value;
                            } else {
                                int32_t th = widget->height - 32;
                                if (th > 0) {
                                    float r = (float)(my - widget->y - 16) / th;
                                    uint32_t nv = sb->min + (uint32_t)(r * (sb->max - sb->min));
                                    if (nv < sb->min) nv = sb->min;
                                    if (nv > sb->max) nv = sb->max;
                                    sb->value = nv;
                                    if (widget->on_change) widget->on_change(widget, widget->userdata);
                                }
                            }
                        }
                    }

                    if (widget->on_click) widget->on_click(widget, widget->userdata);
                    break;
                }
                widget = widget->next;
            }

            if (!widget_clicked && window->has_titlebar) {
                int32_t ty = window->y;
                uint32_t th = window->title_height;
                if (my >= ty && my < ty + (int32_t)th) {
                    if (window->closable) {
                        int32_t cx = window->maximized ? (int32_t)gui_state.screen_width - 25
                                                      : window->x + (int32_t)window->width - 25;
                        int32_t cy = window->y + 5;
                        if (mx >= cx && mx < cx + 15 && my >= cy && my < cy + 15) { wm_request_close(window); return; }
                    }
                    if (window->minimizable) {
                        int32_t mn = window->maximized ? (int32_t)gui_state.screen_width - (window->closable ? 45 : 25)
                                                      : window->x + (int32_t)window->width - (window->closable ? 45 : 25);
                        int32_t myy = window->y + 5;
                        if (mx >= mn && mx < mn + 15 && my >= myy && my < myy + 15) { wm_minimize_window(window); return; }
                    }
                    if (window->maximizable) {
                        int32_t mx2 = window->maximized ? (int32_t)gui_state.screen_width - (window->closable ? 65 : 45)
                                                       : window->x + (int32_t)window->width - (window->closable ? 65 : 45);
                        int32_t my2 = window->y + 5;
                        if (mx >= mx2 && mx < mx2 + 15 && my >= my2 && my < my2 + 15) {
                            if (window->maximized) wm_restore_window(window);
                            else wm_maximize_window(window);
                            return;
                        }
                    }
                    if (window->movable && !window->minimized && !window->maximized) {
                        if (!wm_has_modal_child(window)) {
                            window->drag_offset_x = mx - window->x;
                            window->drag_offset_y = my - window->y;
                            gui_state.dragging_window = window;
                            window->needs_redraw = 1;
                            return;
                        }
                        return;
                    }
                }
                if (window->resizable && !window->maximized && !window->minimized) {
                    uint32_t es = 8, cs = 12;
                    if (mx <= window->x + (int32_t)cs && my <= window->y + (int32_t)cs) { wm_start_resize(window, 1, mx, my); return; }
                    if (mx >= window->x + (int32_t)window->width - (int32_t)cs && my <= window->y + (int32_t)cs) { wm_start_resize(window, 2, mx, my); return; }
                    if (mx <= window->x + (int32_t)cs && my >= window->y + (int32_t)window->height - (int32_t)cs) { wm_start_resize(window, 3, mx, my); return; }
                    if (mx >= window->x + (int32_t)window->width - (int32_t)cs && my >= window->y + (int32_t)window->height - (int32_t)cs) { wm_start_resize(window, 4, mx, my); return; }
                    if (mx <= window->x + (int32_t)es && my > window->y + (int32_t)th) { wm_start_resize(window, 5, mx, my); return; }
                    if (mx >= window->x + (int32_t)window->width - (int32_t)es && my > window->y + (int32_t)th) { wm_start_resize(window, 6, mx, my); return; }
                    if (my >= window->y + (int32_t)window->height - (int32_t)es) { wm_start_resize(window, 8, mx, my); return; }
                }
            }
        } else {
            if (gui_state.focused_window && IS_VALID_WINDOW_PTR(gui_state.focused_window)) {
                gui_state.focused_window->focused = 0;
                gui_state.focused_window->needs_redraw = 1;
            }
            gui_state.focused_window = NULL;
            gui_clear_focus();
        }
    } else if (event->type == EVENT_MOUSE_MOVE) {
        Window* move_win = wm_find_window_at(mx, my);
        if (move_win && move_win->open_dropdown_id != 0) {
            Widget* od = wg_dropdown_open_widget(move_win);
            if (od && od->data) {
                DropdownData* dd = (DropdownData*)od->data;
                uint32_t rh = od->height;
                uint32_t vis = (dd && dd->list) ? dd->list->visible_items : 1;
                if (vis == 0) vis = 1;
                int32_t lx = od->x;
                int32_t ly = od->y + od->height + 1;
                int32_t lw = od->width;
                int32_t lh_total = (int32_t)(rh * vis);
                if (mx >= lx && mx < lx + lw && my >= ly && my < ly + lh_total) {
                    int32_t rel = my - ly;
                    int32_t hv = (int32_t)(rel / (int32_t)rh) + (int32_t)dd->list->scroll_offset;
                    if (hv >= (int32_t)dd->list->item_count) hv = -1;
                    if (move_win->dropdown_hover_index != hv) {
                        move_win->dropdown_hover_index = hv;
                        move_win->needs_redraw = 1;
                    }
                } else if (move_win->dropdown_hover_index != -1) {
                    move_win->dropdown_hover_index = -1;
                    move_win->needs_redraw = 1;
                }
            }
        }

        Window* mouse_win = wm_find_window_at(mx, my);
        if (mouse_win && mouse_win->input_enabled) {
            input_event_t ie;
            ie.type = POZ_EVENT_MOUSE_MOVE;
            ie.window_id = mouse_win->id;
            ie.timestamp = event->timestamp;
            ie.mouse.x = mx - mouse_win->x;
            ie.mouse.y = my - mouse_win->y - (int32_t)mouse_win->title_height;
            ie.mouse.delta_x = mx - mouse_win->x - last_mouse_x;
            ie.mouse.delta_y = my - mouse_win->y - last_mouse_y;
            ie.mouse.buttons = mouse_get_buttons();
            ie.mouse.wheel = 0;
            wm_push_input_event(mouse_win, ie);
        }
        last_mouse_x = mx;
        last_mouse_y = my;

        Window* window = gui_state.first_window;
        while (window) {
            if (IS_VALID_WINDOW_PTR(window)) {
                Widget* widget = window->first_widget;
                while (widget) {
                    if (widget->dragging) {
                        if (widget->type == WIDGET_INPUT) handle_input_mouse_drag(widget, mx, my);
                        else if (widget->type == WIDGET_SLIDER && widget->data) {
                            uint32_t* data = (uint32_t*)widget->data;
                            uint32_t mn = data[0], mx2 = data[1];
                            int32_t rel = mx - widget->x;
                            if (rel < 0) rel = 0;
                            if (rel > (int32_t)widget->width) rel = widget->width;
                            uint32_t v = mn + (rel * (mx2 - mn)) / widget->width;
                            if (v < mn) v = mn;
                            if (v > mx2) v = mx2;
                            data[2] = v;
                            widget->needs_redraw = 1;
                            window->needs_redraw = 1;
                            if (widget->on_change) widget->on_change(widget, widget->userdata);
                        } else if (widget->type == WIDGET_SCROLLBAR && widget->data) {
                            ScrollbarData* sb = (ScrollbarData*)widget->data;
                            if (sb->dragging && sb->vertical) {
                                int32_t d = my - sb->drag_start_pos;
                                int32_t th = widget->height - 32;
                                if (th > 20) {
                                    float dr = (float)d / (th - 20);
                                    int32_t vd = (int32_t)(dr * (sb->max - sb->min));
                                    int32_t nv = sb->drag_start_value + vd;
                                    if (nv < (int32_t)sb->min) nv = sb->min;
                                    if (nv > (int32_t)sb->max) nv = sb->max;
                                    sb->value = nv;
                                    if (widget->on_change) widget->on_change(widget, widget->userdata);
                                }
                            }
                        }
                        return;
                    }
                    widget = widget->next;
                }
            }
            window = window->next;
        }

        window = gui_state.first_window;
        while (window) {
            if (IS_VALID_WINDOW_PTR(window) && window->visible && !window->minimized &&
                point_in_rect_static(mx, my, window->x, window->y, window->width, window->height)) {
                Widget* widget = window->first_widget;
                while (widget) {
                    if (widget->visible && widget->enabled) {
                        uint8_t hov = point_in_rect_static(mx, my, widget->x, widget->y, widget->width, widget->height);
                        if (hov) {
                            if (widget->state != STATE_HOVER && widget->state != STATE_PRESSED) {
                                widget->state = STATE_HOVER; widget->needs_redraw = 1; window->needs_redraw = 1;
                            }
                        } else {
                            if (widget->state == STATE_HOVER) {
                                widget->state = STATE_NORMAL; widget->needs_redraw = 1; window->needs_redraw = 1;
                            }
                        }
                    }
                    widget = widget->next;
                }
                break;
            }
            window = window->next;
        }
    } else if (event->type == EVENT_MOUSE_RELEASE && button == 0) {
        Window* mouse_win = wm_find_window_at(mx, my);
        if (mouse_win && mouse_win->input_enabled) {
            input_event_t ie;
            ie.type = POZ_EVENT_MOUSE_BUTTON;
            ie.window_id = mouse_win->id;
            ie.timestamp = event->timestamp;
            ie.mouse.x = mx - mouse_win->x;
            ie.mouse.y = my - mouse_win->y - (int32_t)mouse_win->title_height;
            ie.mouse.delta_x = 0;
            ie.mouse.delta_y = 0;
            ie.mouse.buttons = 0;
            ie.mouse.wheel = 0;
            wm_push_input_event(mouse_win, ie);
        }
        Window* window = gui_state.first_window;
        while (window) {
            if (IS_VALID_WINDOW_PTR(window)) {
                Widget* widget = window->first_widget;
                while (widget) {
                    if (widget->dragging) {
                        widget->dragging = 0;
                        if (widget->type == WIDGET_SCROLLBAR && widget->data) {
                            ScrollbarData* sb = (ScrollbarData*)widget->data;
                            sb->dragging = 0;
                        }
                        widget->state = widget->focused ? STATE_FOCUSED : STATE_NORMAL;
                        widget->needs_redraw = 1;
                        window->needs_redraw = 1;
                    } else if (widget->state == STATE_PRESSED) {
                        if (point_in_rect_static(mx, my, widget->x, widget->y, widget->width, widget->height))
                            widget->state = STATE_HOVER;
                        else if (widget->focused) widget->state = STATE_FOCUSED;
                        else widget->state = STATE_NORMAL;
                        widget->needs_redraw = 1;
                        window->needs_redraw = 1;
                    }
                    widget = widget->next;
                }
            }
            window = window->next;
        }
    } else if (event->type == EVENT_MOUSE_WHEEL) {
        Window* wheel_win = wm_find_window_at(mx, my);
        if (wheel_win && wheel_win->open_dropdown_id != 0) {
            Widget* od = wg_dropdown_open_widget(wheel_win);
            if (od && od->data) {
                DropdownData* dd = (DropdownData*)od->data;
                uint32_t rh = od->height;
                uint32_t vis = (dd && dd->list) ? dd->list->visible_items : 1;
                if (vis == 0) vis = 1;
                int32_t lx = od->x;
                int32_t ly = od->y + od->height + 1;
                int32_t lw = od->width;
                int32_t lh_total = (int32_t)(rh * vis);
                if (mx >= lx && mx < lx + lw && my >= ly && my < ly + lh_total) {
                    int delta = (event->data2 & 0x80000000) ? 1 : -1;
                    int32_t max_off = (int32_t)dd->list->item_count - (int32_t)dd->list->visible_items;
                    if (max_off < 0) max_off = 0;
                    int32_t no = (int32_t)dd->list->scroll_offset + delta;
                    if (no < 0) no = 0;
                    if (no > max_off) no = max_off;
                    if (no != (int32_t)dd->list->scroll_offset) {
                        dd->list->scroll_offset = (uint32_t)no;
                        od->needs_redraw = 1;
                        wheel_win->needs_redraw = 1;
                    }
                    return;
                }
            }
        }

        Window* mouse_win = wm_find_window_at(mx, my);
        if (mouse_win && mouse_win->input_enabled) {
            input_event_t ie;
            ie.type = POZ_EVENT_MOUSE_WHEEL;
            ie.window_id = mouse_win->id;
            ie.timestamp = event->timestamp;
            ie.mouse.x = mx - mouse_win->x;
            ie.mouse.y = my - mouse_win->y - (int32_t)mouse_win->title_height;
            ie.mouse.delta_x = 0;
            ie.mouse.delta_y = 0;
            ie.mouse.buttons = mouse_get_buttons();
            ie.mouse.wheel = (event->data2 & 0x80000000) ? -1 : 1;
            wm_push_input_event(mouse_win, ie);
        }
        Window* window = wm_find_window_at(mx, my);
        if (window && IS_VALID_WINDOW_PTR(window)) {
            Widget* widget = window->first_widget;
            while (widget) {
                if (widget->visible && widget->enabled &&
                    point_in_rect_static(mx, my, widget->x, widget->y, widget->width, widget->height)) {
                    if (widget->type == WIDGET_LIST && widget->data) {
                        int32_t d = (event->data2 & 0x80000000) ? -1 : 1;
                        wg_list_scroll(widget, -d * 3);
                    }
                    break;
                }
                widget = widget->next;
            }
        }
    }
}

static void draw_text_centered(const char* text, int32_t x, int32_t y,
                               uint32_t w, uint32_t h, uint32_t px, color_t fg) {
    pfont_t* pf = (pfont_t*)font_active_for_size(px);
    if (!pf || !text) return;
    int tw = font_measure_text(pf, text);
    int lh = (int)font_line_height(pf);
    int tx = x + (int)(w - tw) / 2;
    int ty = y + (int)(h - lh) / 2;
    if (tx < x + 2) tx = x + 2;
    if (ty < y + 1) ty = y + 1;
    font_draw_active(tx, ty, text, px, fg);
}

static void draw_text_left(const char* text, int32_t x, int32_t y,
                           uint32_t h, uint32_t px, color_t fg) {
    pfont_t* pf = (pfont_t*)font_active_for_size(px);
    if (!pf || !text) return;
    int lh = (int)font_line_height(pf);
    int ty = y + (int)(h - lh) / 2;
    if (ty < y + 1) ty = y + 1;
    font_draw_active(x, ty, text, px, fg);
}

static void draw_dropdown_header(Widget* widget) {
    DropdownData* dd = (DropdownData*)widget->data;
    if (!dd || !dd->list) return;
    uint32_t bg = (widget->state == STATE_DISABLED) ? 0xCCCCCC :
                  ((widget->focused || dd->expanded) ? INPUT_BG_COLOR : INPUT_BG_COLOR);
    vesa_draw_rect(widget->x, widget->y, widget->width, widget->height, bg);
    uint32_t bdr = dd->expanded ? GUI_ACCENT : 0x808080;
    vesa_draw_rect(widget->x, widget->y, widget->width, 1, bdr);
    vesa_draw_rect(widget->x, widget->y + widget->height - 1, widget->width, 1, bdr);
    vesa_draw_rect(widget->x, widget->y, 1, widget->height, bdr);
    vesa_draw_rect(widget->x + widget->width - 1, widget->y, 1, widget->height, bdr);

    const char* sel_text = "";
    if (dd->list->item_count > 0 &&
        dd->list->selected_index < dd->list->item_count &&
        dd->list->items[dd->list->selected_index]) {
        sel_text = dd->list->items[dd->list->selected_index]->text;
    }
    if (sel_text && sel_text[0]) {
        pfont_t* pf = (pfont_t*)font_active_for_size(12);
        if (pf) {
            int lh = (int)font_line_height(pf);
            int ty = widget->y + (int)(widget->height - lh) / 2;
            if (ty < widget->y + 1) ty = widget->y + 1;
            font_draw_active(widget->x + 6, ty, sel_text, 12, INPUT_TEXT_COLOR);
        }
    }

    int ax = widget->x + widget->width - 14;
    int ay = widget->y + widget->height / 2 - 3;
    for (int i = 0; i < 4; i++) {
        vesa_draw_rect(ax + i, ay + i, 1, 1, 0x404040);
        vesa_draw_rect(ax + (6 - i), ay + i, 1, 1, 0x404040);
    }
}

static void draw_dropdown_popup(Window* window, Widget* widget) {
    DropdownData* dd = (DropdownData*)widget->data;
    if (!dd || !dd->list) return;
    if (!dd->expanded) return;
    if (dd->list->item_count == 0) return;

    uint32_t rh = widget->height;
    uint32_t vis = dd->list->visible_items;
    if (vis == 0) vis = 1;
    uint32_t total = dd->list->item_count;
    uint32_t max_visible = vis;
    if (total < max_visible) max_visible = total;

    int32_t lx = widget->x;
    int32_t ly = widget->y + widget->height + 1;
    int32_t lw = widget->width;
    int32_t lh_total = (int32_t)(rh * max_visible);

    vesa_draw_rect(lx, ly, lw, lh_total, LIST_BG_COLOR);
    vesa_draw_rect(lx, ly, lw, 1, 0x808080);
    vesa_draw_rect(lx, ly + lh_total - 1, lw, 1, 0x808080);
    vesa_draw_rect(lx, ly, 1, lh_total, 0x808080);
    vesa_draw_rect(lx + lw - 1, ly, 1, lh_total, 0x808080);

    pfont_t* pf = (pfont_t*)font_active_for_size(12);
    int lh_font = pf ? (int)font_line_height(pf) : 14;

    for (uint32_t i = 0; i < max_visible; i++) {
        uint32_t abs_idx = dd->list->scroll_offset + i;
        if (abs_idx >= total) break;
        ListItem* it = dd->list->items[abs_idx];
        if (!it) continue;

        int32_t ry = ly + (int32_t)(i * rh);
        uint32_t bg = LIST_BG_COLOR;
        uint32_t fg = LIST_TEXT_COLOR;
        if ((int32_t)abs_idx == window->dropdown_hover_index) {
            bg = LIST_HOVER_COLOR;
            fg = 0x000000;
        } else if (abs_idx == dd->list->selected_index) {
            bg = LIST_SELECTED_COLOR;
            fg = 0xFFFFFF;
        }
        vesa_draw_rect(lx + 1, ry, lw - 2, rh, bg);
        if (pf && it->text[0]) {
            int ty = ry + (int)(rh - lh_font) / 2;
            if (ty < ry + 1) ty = ry + 1;
            font_draw_active(lx + 6, ty, it->text, 12, fg);
        }
    }
}



void layout_overlay_render(void) {
    if (!keyboard_overlay_active()) {
        if (g_overlay_prev_x >= 0) {
            vesa_restore_rect_from_cache(g_overlay_prev_x, g_overlay_prev_y,
                                         g_overlay_prev_w, g_overlay_prev_h);
            vesa_mark_dirty((uint32_t)g_overlay_prev_x, (uint32_t)g_overlay_prev_y,
                            g_overlay_prev_w, g_overlay_prev_h);
            g_overlay_prev_x = -1;
            g_overlay_prev_y = -1;
            g_overlay_prev_w = 0;
            g_overlay_prev_h = 0;
        }
        return;
    }
    if (!gui_state.initialized) return;

    keymap_info_t list[KEYMAP_MAX_ACTIVE];
    int n = keymap_get_cached(list, KEYMAP_MAX_ACTIVE);
    if (n <= 0) return;

    int selected_idx = keyboard_overlay_selected_index();
    const char* active = keymap_get_active_code();

    const uint32_t row_h = 32;
    const uint32_t pad = 8;
    const uint32_t width = 200;
    const uint32_t height = (uint32_t)n * row_h + pad * 2;
    const uint32_t margin = 24;

    int32_t ox = (int32_t)gui_state.screen_width - (int32_t)width - (int32_t)margin;
    int32_t oy = (int32_t)(gui_state.screen_height - TASKBAR_HEIGHT - height) / 2;
    if (ox < 0) ox = 0;
    if (oy < 0) oy = 0;

    vesa_draw_rect(ox, oy, width, height, 0x202020);
    vesa_draw_rect(ox, oy, width, 1, 0x808080);
    vesa_draw_rect(ox, oy + height - 1, width, 1, 0x808080);
    vesa_draw_rect(ox, oy, 1, height, 0x808080);
    vesa_draw_rect(ox + width - 1, oy, 1, height, 0x808080);

    for (int i = 0; i < n; i++) {
        int32_t ry = oy + (int32_t)pad + i * (int32_t)row_h;
        uint8_t is_highlighted = 0;
        if (selected_idx >= 0 && selected_idx < n) {
            is_highlighted = (i == selected_idx);
        } else {
            is_highlighted = (strcmp(list[i].code, active) == 0);
        }
        uint32_t bg = is_highlighted ? 0x3E7CB8 : 0x303030;
        vesa_draw_rect(ox + (int32_t)pad, ry, width - pad * 2, row_h - 2, bg);

        pfont_t* pf = (pfont_t*)font_active_for_size(16);
        if (pf) {
            int lh = (int)font_line_height(pf);
            int ty = ry + (int)((row_h - 2) - lh) / 2;
            if (ty < ry + 1) ty = ry + 1;
            font_draw_active((uint32_t)(ox + pad + 8), (uint32_t)ty, list[i].display, 16, 0xFFFFFF);
        }
    }
    g_overlay_prev_x = ox;
    g_overlay_prev_y = oy;
    g_overlay_prev_w = width;
    g_overlay_prev_h = height;
    vesa_mark_dirty((uint32_t)ox, (uint32_t)oy, width, height);
}

void gui_render(void) {
    if (!gui_state.initialized) return;

    uint8_t shutdown_active = is_shutdown_mode_active();

    uint8_t has_visible = 0;
    Window* window = gui_state.first_window;
    while (window) {
        if (IS_VALID_WINDOW_PTR(window) && window->visible && !window->minimized) { has_visible = 1; break; }
        window = window->next;
    }

    if (has_visible) {
        Window* windows[64];
        uint32_t count = 0;
        window = gui_state.first_window;
        while (window && count < 64) {
            if (IS_VALID_WINDOW_PTR(window) && window->visible && !window->minimized)
                windows[count++] = window;
            window = window->next;
        }
        for (uint32_t i = 0; i < count - 1; i++) {
            for (uint32_t j = 0; j < count - i - 1; j++) {
                if (windows[j]->z_index > windows[j + 1]->z_index) {
                    Window* t = windows[j]; windows[j] = windows[j + 1]; windows[j + 1] = t;
                }
            }
        }

        for (uint32_t i = 0; i < count; i++) {
            window = windows[i];
            if (!IS_VALID_WINDOW_PTR(window) || !window->visible || window->minimized) continue;
            if (start_menu_owns_window(window)) continue;
            if (!window->needs_redraw && !window->dragging && !window->resizing) {
                if (!window->canvas_enabled || !window->canvas_front) continue;
            }

            if (window->has_titlebar && !window->maximized)
                vesa_draw_rect(window->x + 4, window->y + 4, window->width, window->height, 0x888888);
            if (!window->transparent)
                vesa_draw_rect(window->x, window->y, window->width, window->height, WINDOW_BG_COLOR);

            if (window->canvas_enabled && window->canvas_front) {
                uint32_t w = window->canvas_width;
                uint32_t h = window->canvas_height;
                if (w > window->width) w = window->width;
                if (h > window->height - window->title_height) h = window->height - window->title_height;
                if (w > 0 && h > 0) {
                    if (window->transparent)
                        vesa_blit_alpha(window->x, window->y + window->title_height, window->canvas_front, w, h);
                    else
                        vesa_blit(window->x, window->y + window->title_height, window->canvas_front, w, h);
                }
                window->canvas_swap_pending = 0;
            }

            if (window->has_titlebar) {
                uint32_t title_color = window->focused ? WINDOW_TITLE_ACTIVE : WINDOW_TITLE_COLOR;
                vesa_draw_rect(window->x, window->y, window->width, window->title_height, title_color);

                if (window->title) {
                    uint32_t title_text_color = window->focused ? WINDOW_TITLE_TEXT_ACTIVE : WINDOW_TITLE_TEXT_COLOR;
                    pfont_t* pf = (pfont_t*)font_active_for_size(16);
                    if (pf) {
                        int tw = font_measure_text(pf, window->title);
                        int lh = (int)font_line_height(pf);
                        int tx = window->x + 8;
                        int ty = window->y + (int)(window->title_height - lh) / 2;
                        if (tx + tw > window->x + (int32_t)window->width - 80)
                            tx = window->x + (int32_t)window->width - 80 - tw;
                        if (tx < window->x + 4) tx = window->x + 4;
                        font_draw_active(tx, ty, window->title, 16, title_text_color);
                    }
                }

                uint32_t button_y = window->y + 5;

                if (window->maximizable) {
                    int32_t max_x = window->maximized ? (int32_t)gui_state.screen_width - (window->closable ? 65 : 45)
                                                     : window->x + window->width - (window->closable ? 65 : 45);
                    vesa_draw_rect(max_x, button_y, 15, 15, WINDOW_BUTTON_COLOR);
                    vesa_draw_rect(max_x + 3, button_y + 3, 9, 1, 0x000000);
                    vesa_draw_rect(max_x + 3, button_y + 11, 9, 1, 0x000000);
                    vesa_draw_rect(max_x + 3, button_y + 3, 1, 9, 0x000000);
                    vesa_draw_rect(max_x + 11, button_y + 3, 1, 9, 0x000000);
                    vesa_draw_rect(max_x, button_y, 15, 1, WINDOW_BORDER_COLOR);
                    vesa_draw_rect(max_x, button_y + 14, 15, 1, WINDOW_BORDER_COLOR);
                    vesa_draw_rect(max_x, button_y, 1, 15, WINDOW_BORDER_COLOR);
                    vesa_draw_rect(max_x + 14, button_y, 1, 15, WINDOW_BORDER_COLOR);
                }
                if (window->minimizable) {
                    int32_t min_x = window->maximized ? (int32_t)gui_state.screen_width - (window->closable ? 45 : 25)
                                                     : window->x + window->width - (window->closable ? 45 : 25);
                    vesa_draw_rect(min_x, button_y, 15, 15, WINDOW_BUTTON_COLOR);
                    vesa_draw_rect(min_x + 4, button_y + 7, 7, 1, 0x000000);
                    vesa_draw_rect(min_x, button_y, 15, 1, WINDOW_BORDER_COLOR);
                    vesa_draw_rect(min_x, button_y + 14, 15, 1, WINDOW_BORDER_COLOR);
                    vesa_draw_rect(min_x, button_y, 1, 15, WINDOW_BORDER_COLOR);
                    vesa_draw_rect(min_x + 14, button_y, 1, 15, WINDOW_BORDER_COLOR);
                }
                if (window->closable) {
                    int32_t close_x = window->maximized ? (int32_t)gui_state.screen_width - 25
                                                       : window->x + window->width - 25;
                    vesa_draw_rect(close_x, button_y, 15, 15, WINDOW_BUTTON_COLOR);
                    vesa_draw_line(close_x + 4, button_y + 4, close_x + 10, button_y + 10, 0x000000);
                    vesa_draw_line(close_x + 10, button_y + 4, close_x + 4, button_y + 10, 0x000000);
                    vesa_draw_rect(close_x, button_y, 15, 1, WINDOW_BORDER_COLOR);
                    vesa_draw_rect(close_x, button_y + 14, 15, 1, WINDOW_BORDER_COLOR);
                    vesa_draw_rect(close_x, button_y, 1, 15, WINDOW_BORDER_COLOR);
                    vesa_draw_rect(close_x + 14, button_y, 1, 15, WINDOW_BORDER_COLOR);
                }
            }

            uint32_t border_color = WINDOW_BORDER_COLOR;
            if (window->has_titlebar && !window->maximized) {
                vesa_draw_rect(window->x, window->y, window->width, 1, border_color);
                vesa_draw_rect(window->x, window->y + window->height - 1, window->width, 1, border_color);
                vesa_draw_rect(window->x, window->y, 1, window->height, border_color);
                vesa_draw_rect(window->x + window->width - 1, window->y, 1, window->height, border_color);
                if (window->resizable && !window->maximized) {
                    uint32_t cs = 8;
                    vesa_draw_line(window->x + window->width - cs, window->y + window->height - 1,
                                   window->x + window->width - 1, window->y + window->height - cs, 0x808080);
                    vesa_draw_line(window->x, window->y + window->height - cs,
                                   window->x + cs, window->y + window->height - 1, 0x808080);
                }
            } else if (window->maximized) {
                vesa_draw_rect(window->x, window->y + window->height - 1, window->width, 1, border_color);
            }

            Widget* widget = window->first_widget;
            while (widget) {
                if (!widget->visible) { widget = widget->next; continue; }
                if (widget->draw) { widget->draw(widget); widget = widget->next; continue; }

                switch (widget->type) {
                    case WIDGET_BUTTON: {
                        uint32_t btn_color;
                        switch (widget->state) {
                            case STATE_HOVER: btn_color = WINDOW_BUTTON_HOVER; break;
                            case STATE_PRESSED: btn_color = WINDOW_BUTTON_PRESSED; break;
                            case STATE_DISABLED: btn_color = 0xCCCCCC; break;
                            default: btn_color = WINDOW_BUTTON_COLOR; break;
                        }
                        vesa_draw_rect(widget->x, widget->y, widget->width, widget->height, btn_color);
                        vesa_draw_rect(widget->x, widget->y, widget->width, 1, border_color);
                        vesa_draw_rect(widget->x, widget->y + widget->height - 1, widget->width, 1, border_color);
                        vesa_draw_rect(widget->x, widget->y, 1, widget->height, border_color);
                        vesa_draw_rect(widget->x + widget->width - 1, widget->y, 1, widget->height, border_color);
                        if (widget->text) {
                            uint32_t text_color = (widget->state == STATE_DISABLED) ? 0x888888 : 0x000000;
                            draw_text_centered(widget->text, widget->x, widget->y,
                                               widget->width, widget->height, 16, text_color);
                        }
                        break;
                    }
                    case WIDGET_LABEL:
                        if (widget->text) {
                            pfont_t* pf = (pfont_t*)font_active_for_size(16);
                            if (pf) {
                                int tw = font_measure_text(pf, widget->text);
                                int lh = (int)font_line_height(pf);
                                int lx = widget->x;
                                if (widget->text_align & TEXT_ALIGN_CENTER) {
                                    uint32_t pw = widget->parent_window ? widget->parent_window->width : gui_state.screen_width;
                                    int px0 = widget->parent_window ? widget->parent_window->x : 0;
                                    lx = px0 + ((int)pw - tw) / 2;
                                } else if (widget->text_align & TEXT_ALIGN_RIGHT) {
                                    uint32_t pw = widget->parent_window ? widget->parent_window->width : gui_state.screen_width;
                                    int px0 = widget->parent_window ? widget->parent_window->x : 0;
                                    lx = px0 + (int)pw - tw - 4;
                                }
                                int ly = widget->y;
                                if (widget->text_align & TEXT_ALIGN_MIDDLE)
                                    ly = widget->y + (int)(widget->height - lh) / 2;
                                if (lx < 0) lx = 2;
                                if (ly < 0) ly = 2;
                                font_draw_active(lx, ly, widget->text, 16, 0x000000);
                            }
                        }
                        break;
                    case WIDGET_CHECKBOX: {
                        uint32_t bx = widget->x;
                        uint32_t by = widget->y + 2;
                        uint32_t bs = 14;
                        vesa_draw_rect(bx, by, bs, bs, CHECKBOX_COLOR);
                        vesa_draw_rect(bx, by, bs, 1, WINDOW_BORDER_COLOR);
                        vesa_draw_rect(bx, by + bs - 1, bs, 1, WINDOW_BORDER_COLOR);
                        vesa_draw_rect(bx, by, 1, bs, WINDOW_BORDER_COLOR);
                        vesa_draw_rect(bx + bs - 1, by, 1, bs, WINDOW_BORDER_COLOR);
                        if (widget->data && *((uint8_t*)widget->data))
                            vesa_draw_rect(bx + 3, by + 3, 8, 8, CHECKBOX_CHECKED_COLOR);
                        if (widget->text) {
                            pfont_t* pf = (pfont_t*)font_active_for_size(16);
                            if (pf) {
                                int lh = (int)font_line_height(pf);
                                int ly = widget->y + (int)(widget->height - lh) / 2;
                                font_draw_active(widget->x + 20, ly, widget->text, 16, 0x000000);
                            }
                        }
                        break;
                    }
                    case WIDGET_SLIDER: {
                        uint32_t* data = (uint32_t*)widget->data;
                        if (!data) break;
                        uint32_t mn = data[0], mx2 = data[1], v = data[2];
                        uint32_t th = 6;
                        uint32_t ty = widget->y + (widget->height - th) / 2;
                        vesa_draw_rect(widget->x, ty, widget->width, th, SLIDER_TRACK_COLOR);
                        vesa_draw_rect(widget->x, ty, widget->width, 1, 0x606060);
                        vesa_draw_rect(widget->x, ty + th - 1, widget->width, 1, 0xA0A0A0);
                        if (mx2 > mn) {
                            uint32_t fw = (v - mn) * widget->width / (mx2 - mn);
                            if (fw > 0) vesa_draw_rect(widget->x, ty, fw, th, SLIDER_FILL_COLOR);
                        }
                        uint32_t hs = 16;
                        uint32_t hx = widget->x;
                        if (mx2 > mn) hx = widget->x + (v - mn) * (widget->width - hs) / (mx2 - mn);
                        uint32_t hy = widget->y + (widget->height - hs) / 2;
                        vesa_draw_rect(hx, hy, hs, hs, SLIDER_HANDLE_COLOR);
                        vesa_draw_rect(hx, hy, hs, 1, 0x808080);
                        vesa_draw_rect(hx, hy + hs - 1, hs, 1, 0x404040);
                        vesa_draw_rect(hx, hy, 1, hs, 0x808080);
                        vesa_draw_rect(hx + hs - 1, hy, 1, hs, 0x404040);
                        break;
                    }
                    case WIDGET_PROGRESSBAR: {
                        uint32_t v = widget->data ? *((uint32_t*)widget->data) : 0;
                        vesa_draw_rect(widget->x, widget->y, widget->width, widget->height, PROGRESSBAR_BG_COLOR);
                        vesa_draw_rect(widget->x, widget->y, widget->width, 1, 0x808080);
                        vesa_draw_rect(widget->x, widget->y + widget->height - 1, widget->width, 1, 0x808080);
                        vesa_draw_rect(widget->x, widget->y, 1, widget->height, 0x808080);
                        vesa_draw_rect(widget->x + widget->width - 1, widget->y, 1, widget->height, 0x808080);
                        if (v > 0 && widget->width > 2) {
                            uint32_t fw = (v * (widget->width - 2)) / 100;
                            if (fw > 0) {
                                vesa_draw_rect(widget->x + 1, widget->y + 1, fw, widget->height - 2, PROGRESSBAR_FILL_COLOR);
                                if (fw > 4) {
                                    vesa_draw_rect(widget->x + 1, widget->y + 1, fw, 1, PROGRESSBAR_FILL_HIGHLIGHT);
                                    vesa_draw_rect(widget->x + 1, widget->y + widget->height - 2, fw, 1, PROGRESSBAR_FILL_SHADOW);
                                }
                            }
                        }
                        break;
                    }
                                        case WIDGET_INPUT: {
                        widget->focused = (widget == gui_state.focus_widget) ? 1 : 0;
                        vesa_draw_rect(widget->x, widget->y, widget->width, widget->height, INPUT_BG_COLOR);
                        uint32_t bdr = widget->focused ? GUI_ACCENT : 0x808080;
                        vesa_draw_rect(widget->x, widget->y, widget->width, 1, bdr);
                        vesa_draw_rect(widget->x, widget->y + widget->height - 1, widget->width, 1, bdr);
                        vesa_draw_rect(widget->x, widget->y, 1, widget->height, bdr);
                        vesa_draw_rect(widget->x + widget->width - 1, widget->y, 1, widget->height, bdr);

                        InputData* input = (InputData*)widget->data;
                        if (!input || !input->buffer) break;

                        pfont_t* pf = (pfont_t*)font_active_for_size(16);
                        if (!pf) pf = (pfont_t*)font_active_for_size(12);
                        if (!pf) break;

                        int lh = (int)font_line_height(pf);
                        int ty = widget->y + (int)(widget->height - lh) / 2;
                        if (ty < widget->y + 1) ty = widget->y + 1;
                        int tx = widget->x + 4;

                        uint32_t blen = (uint32_t)strlen(input->buffer);

                        uint32_t sel_a = input->selection_start;
                        uint32_t sel_b = input->selection_end;
                        uint32_t sel_start = sel_a < sel_b ? sel_a : sel_b;
                        uint32_t sel_end   = sel_a < sel_b ? sel_b : sel_a;

                        uint32_t scroll_byte = gui_utf8_byte_offset(input->buffer, input->scroll_offset);
                        int prefix_px = text_offset_px(input->buffer, blen, scroll_byte, pf);

                        const char* p = input->buffer;
                        uint32_t byte_idx = 0;
                        while (*p && byte_idx < blen) {
                            int clen = 0;
                            gui_utf8_decode(p, &clen);
                            if (clen <= 0) clen = 1;
                            if (byte_idx < scroll_byte) {
                                byte_idx += (uint32_t)clen;
                                p += clen;
                                continue;
                            }

                            char tmp[8];
                            int tn = 0;
                            for (int i = 0; i < clen && tn < 7; i++) tmp[tn++] = p[i];
                            tmp[tn] = '\0';
                            int cw = font_measure_text(pf, tmp);

                            int char_x = tx + (text_offset_px(input->buffer, blen, byte_idx, pf) - prefix_px);
                            if (char_x + cw > widget->x + (int)widget->width - 2) break;

                            uint8_t in_sel = (byte_idx >= sel_start && byte_idx < sel_end);
                            if (in_sel) {
                                vesa_draw_rect(char_x, widget->y + 2, cw, widget->height - 4, INPUT_SELECTION_COLOR);
                            }

                            char disp_buf[8];
                            int dn = 0;
                            if (input->password_mode) {
                                disp_buf[0] = '*';
                                dn = 1;
                            } else {
                                for (int i = 0; i < clen; i++) disp_buf[dn++] = p[i];
                            }
                            disp_buf[dn] = '\0';
                            uint32_t fg = in_sel ? 0xFFFFFF : INPUT_TEXT_COLOR;
                            font_draw_text(pf, char_x, ty, disp_buf, fg);

                            byte_idx += (uint32_t)clen;
                            p += clen;
                        }

                        if (widget->focused) {
                            static uint32_t last_blink = 0;
                            uint32_t now = timer_get_ticks();
                            if (now - last_blink > 50) {
                                input->cursor_visible = !input->cursor_visible;
                                last_blink = now;
                            }
                            if (input->cursor_visible) {
                                uint32_t cp_cur = input->cursor_pos;
                                if (cp_cur < scroll_byte) cp_cur = scroll_byte;
                                int cx_off = text_offset_px(input->buffer, blen, cp_cur, pf) - prefix_px;
                                int cur_x = tx + cx_off;
                                if (cur_x >= widget->x + 2 && cur_x < widget->x + (int)widget->width - 2)
                                    vesa_draw_line(cur_x, widget->y + 3, cur_x, widget->y + widget->height - 4, INPUT_TEXT_COLOR);
                            }
                        }
                        break;
                    }
                    case WIDGET_DROPDOWN: {
                        draw_dropdown_header(widget);
                        break;
                    }
                    default:
                        break;
                }
                widget = widget->next;
            }

            Widget* dw = window->first_widget;
            while (dw) {
                if (dw->visible && dw->type == WIDGET_DROPDOWN) {
                    draw_dropdown_popup(window, dw);
                }
                dw = dw->next;
            }

        {
            int32_t mx = (int32_t)window->x - 5; if (mx < 0) mx = 0;
            int32_t my = (int32_t)window->y - 5; if (my < 0) my = 0;
            vesa_mark_dirty((uint32_t)mx, (uint32_t)my,
                            window->width + 10 + (window->x - mx),
                            window->height + 10 + (window->y - my));
        }
        }
    }

    taskbar_render();
    if (start_menu_is_visible()) start_menu_render();

    layout_overlay_render();

    if (shutdown_active) {
        render_darken_effect();
        if (shutdown_is_preparing()) {
            render_prepare_window();
        } else {
            Window* dialog = get_shutdown_dialog();
            if (dialog && IS_VALID_WINDOW_PTR(dialog) && dialog->visible) {
                vesa_draw_rect(dialog->x, dialog->y, dialog->width, dialog->height, WINDOW_BG_COLOR);
                if (dialog->has_titlebar) {
                    vesa_draw_rect(dialog->x, dialog->y, dialog->width, dialog->title_height, WINDOW_TITLE_ACTIVE);
                    if (dialog->title) {
                        pfont_t* pf = (pfont_t*)font_active_for_size(16);
                        if (pf) {
                            int lh = (int)font_line_height(pf);
                            int ty = dialog->y + (int)(dialog->title_height - lh) / 2;
                            font_draw_active(dialog->x + 8, ty, dialog->title, 16, WINDOW_TITLE_TEXT_ACTIVE);
                        }
                    }
                }
                vesa_draw_rect(dialog->x, dialog->y, dialog->width, 1, WINDOW_BORDER_COLOR);
                vesa_draw_rect(dialog->x, dialog->y + dialog->height - 1, dialog->width, 1, WINDOW_BORDER_COLOR);
                vesa_draw_rect(dialog->x, dialog->y, 1, dialog->height, WINDOW_BORDER_COLOR);
                vesa_draw_rect(dialog->x + dialog->width - 1, dialog->y, 1, dialog->height, WINDOW_BORDER_COLOR);

                Widget* w = dialog->first_widget;
                while (w) {
                    if (!w->visible) { w = w->next; continue; }
                    if (w->type == WIDGET_BUTTON) {
                        uint32_t bc;
                        switch (w->state) {
                            case STATE_HOVER: bc = WINDOW_BUTTON_HOVER; break;
                            case STATE_PRESSED: bc = WINDOW_BUTTON_PRESSED; break;
                            case STATE_DISABLED: bc = 0xCCCCCC; break;
                            default: bc = WINDOW_BUTTON_COLOR; break;
                        }
                        vesa_draw_rect(w->x, w->y, w->width, w->height, bc);
                        vesa_draw_rect(w->x, w->y, w->width, 1, WINDOW_BORDER_COLOR);
                        vesa_draw_rect(w->x, w->y + w->height - 1, w->width, 1, WINDOW_BORDER_COLOR);
                        vesa_draw_rect(w->x, w->y, 1, w->height, WINDOW_BORDER_COLOR);
                        vesa_draw_rect(w->x + w->width - 1, w->y, 1, w->height, WINDOW_BORDER_COLOR);
                        if (w->text) draw_text_centered(w->text, w->x, w->y, w->width, w->height, 16, 0x000000);
                    } else if (w->type == WIDGET_LABEL) {
                        if (w->text) {
                            pfont_t* pf = (pfont_t*)font_active_for_size(16);
                            if (pf) {
                                int lh = (int)font_line_height(pf);
                                int ty = w->y;
                                if (w->text_align & TEXT_ALIGN_MIDDLE) ty = w->y + (int)(w->height - lh) / 2;
                                font_draw_active(w->x, ty, w->text, 16, 0x000000);
                            }
                        }
                    }
                    w = w->next;
                }
                vesa_mark_dirty(dialog->x - 5, dialog->y - 5, dialog->width + 10, dialog->height + 10);
            }
        }
    }
}

void gui_force_redraw(void) {
    Window* window = gui_state.first_window;
    while (window) {
        if (IS_VALID_WINDOW_PTR(window)) window->needs_redraw = 1;
        window = window->next;
    }
}

void check_stack_overflow(void) {
    uint32_t current_esp;
    asm volatile("mov %%esp, %0" : "=r"(current_esp));
    uint32_t stack_used = (uint32_t)&stack_guard - current_esp;
    if (stack_used > 15872) {
        serial_puts("\n[WARNING] Stack almost full! Used: ");
        serial_puts_num(stack_used);
        serial_puts(" bytes\n");
    }
    if (stack_guard != 0xDEADBEEF) {
        vesa_fill(0x000000);
        vesa_draw_text(200, 300, "KERNEL PANIC: Stack Overflow", 0xFF0000, 0x000000);
        vesa_draw_text(200, 330, "Check serial output", 0xFFFFFF, 0x000000);
        vesa_swap_buffers();
        serial_puts("\n*** KERNEL PANIC: Stack Overflow ***\n");
        serial_puts("Guard value: 0x");
        serial_puts_num_hex(stack_guard);
        serial_puts("\n");
        asm volatile("cli");
        while(1) asm volatile("hlt");
    }
}

uint32_t get_screen_width(void)  { return gui_state.screen_width; }
uint32_t get_screen_height(void) { return gui_state.screen_height; }

void gui_draw_text(uint32_t x, uint32_t y, const char* key,
                   uint32_t px, color_t fg) {
    font_draw_active(x, y, L(key), px, fg);
}

void gui_draw_text_bg(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                      const char* key, uint32_t px,
                      color_t fg, color_t bg) {
    vesa_draw_rect(x, y, w, h, bg);
    gui_draw_text(x, y, key, px, fg);
}

int gui_measure_text(const char* key, uint32_t px) {
    const pfont_t* pf = font_active_for_size(px);
    if (!pf) return 0;
    return font_measure_text((pfont_t*)pf, L(key));
}