#include "gui/gui.h"
#include "drivers/serial.h"
#include "kernel/memory.h"
#include "kernel/task.h"
#include "kernel/lang.h"
#include "core/event.h"
#include "lib/string.h"
#include "drivers/timer.h"

static inline void safe_remove_window_from_list(Window* window) {
    if (!window) return;
    
    if (window->prev) {
        window->prev->next = window->next;
    } else {
        gui_state.first_window = window->next;
    }
    
    if (window->next) {
        window->next->prev = window->prev;
    } else {
        gui_state.last_window = window->prev;
    }
    
    window->prev = NULL;
    window->next = NULL;
}

static inline void safe_add_window_to_list(Window* window) {
    if (!window) return;
    
    window->prev = gui_state.last_window;
    window->next = NULL;
    
    if (gui_state.last_window) {
        gui_state.last_window->next = window;
    } else {
        gui_state.first_window = window;
    }
    
    gui_state.last_window = window;
}

int wm_has_modal_child(Window* window) {
    if (!window) return 0;
    Window* w = gui_state.first_window;
    while (w) {
        if (IS_VALID_WINDOW_PTR(w) && w != window &&
            w->modal && w->visible && !w->minimized &&
            w->modal_parent == window->id) {
            return 1;
        }
        w = w->next;
    }
    return 0;
}

static inline uint32_t mark_x(int32_t x) {
    return (x < 0) ? 0u : (uint32_t)x;
}

static inline uint32_t mark_w(int32_t x, uint32_t w, uint32_t screen_w) {
    if (x < 0) {
        uint32_t adj = (uint32_t)(-x);
        if (adj >= w) return 0;
        w -= adj;
    }
    return w;
}

void wm_start_resize(Window* window, uint32_t edge, int32_t mouse_x, int32_t mouse_y) {
    if (!IS_VALID_WINDOW_PTR(window) || !window->resizable || window->maximized) return;
    if (wm_has_modal_child(window)) return;
    
    window->resizing = 1;
    window->resize_corner = edge;
    window->resize_start_x = mouse_x;
    window->resize_start_y = mouse_y;
    window->resize_start_width = window->width;
    window->resize_start_height = window->height;
    window->drag_offset_x = window->x;
    window->drag_offset_y = window->y;
}

void wm_do_resize(Window* window, int32_t mouse_x, int32_t mouse_y) {
    if (!IS_VALID_WINDOW_PTR(window) || !window->resizing) return;
    if (wm_has_modal_child(window)) return;
    
    int32_t delta_x = mouse_x - window->resize_start_x;
    int32_t delta_y = mouse_y - window->resize_start_y;
    
    int32_t new_x = window->drag_offset_x;
    int32_t new_y = window->drag_offset_y;
    int32_t new_width = window->resize_start_width;
    int32_t new_height = window->resize_start_height;
    
    switch (window->resize_corner) {
        case 1:
            new_width = window->resize_start_width - delta_x;
            new_height = window->resize_start_height - delta_y;
            new_x = window->drag_offset_x + delta_x;
            new_y = window->drag_offset_y + delta_y;
            break;
        case 2:
            new_width = window->resize_start_width + delta_x;
            new_height = window->resize_start_height - delta_y;
            new_y = window->drag_offset_y + delta_y;
            break;
        case 3:
            new_width = window->resize_start_width - delta_x;
            new_height = window->resize_start_height + delta_y;
            new_x = window->drag_offset_x + delta_x;
            break;
        case 4:
            new_width = window->resize_start_width + delta_x;
            new_height = window->resize_start_height + delta_y;
            break;
        case 5:
            new_width = window->resize_start_width - delta_x;
            new_x = window->drag_offset_x + delta_x;
            break;
        case 6:
            new_width = window->resize_start_width + delta_x;
            break;
        case 7:
            new_height = window->resize_start_height - delta_y;
            new_y = window->drag_offset_y + delta_y;
            break;
        case 8:
            new_height = window->resize_start_height + delta_y;
            break;
    }
    
    if (new_width < 100) {
        if (window->resize_corner == 1 || window->resize_corner == 3 || window->resize_corner == 5) 
            new_x = window->drag_offset_x + (window->resize_start_width - 100);
        new_width = 100;
    }
    if (new_height < 100) {
        if (window->resize_corner == 1 || window->resize_corner == 2 || window->resize_corner == 7) 
            new_y = window->drag_offset_y + (window->resize_start_height - 100);
        new_height = 100;
    }
    
    int32_t screen_width = gui_state.screen_width;
    int32_t screen_height = gui_state.screen_height - TASKBAR_HEIGHT;
    
    if (new_width > screen_width - 50) {
        if (window->resize_corner == 2 || window->resize_corner == 4 || window->resize_corner == 6) {
            new_width = screen_width - 50;
        } else {
            new_width = screen_width - 50;
            new_x = screen_width - new_width;
        }
    }
    if (new_height > screen_height - 50) {
        if (window->resize_corner == 3 || window->resize_corner == 4 || window->resize_corner == 8) {
            new_height = screen_height - 50;
        } else {
            new_height = screen_height - 50;
            new_y = screen_height - new_height;
        }
    }
    
    if (new_x < 0) new_x = 0;
    if (new_y < 0) new_y = 0;
    if (new_x + new_width > screen_width) new_x = screen_width - new_width;
    if (new_y + new_height > screen_height) new_y = screen_height - new_height;
    
    if (window->x == new_x && window->y == new_y && 
        window->width == (uint32_t)new_width && window->height == (uint32_t)new_height) {
        return;
    }
    
    int32_t old_x = window->x;
    int32_t old_y = window->y;
    uint32_t old_w = window->width;
    uint32_t old_h = window->height;
    
    window->x = new_x;
    window->y = new_y;
    window->width = new_width;
    window->height = new_height;
    
    if (window->canvas_enabled) {
        uint32_t new_canvas_width = window->width;
        uint32_t new_canvas_height = window->height - window->title_height;
        
        uint32_t needed = new_canvas_width * new_canvas_height;
        if (needed <= window->canvas_capacity) {
            window->canvas_width = new_canvas_width;
            window->canvas_height = new_canvas_height;
            
            for (uint32_t i = 0; i < needed; i++) {
                if (window->canvas_back) window->canvas_back[i] = 0x00000000;
                if (window->canvas_front) window->canvas_front[i] = 0x00000000;
            }
            window->canvas_swap_pending = 0;
        } else {
            uint32_t* new_back = (uint32_t*)kmalloc(needed * sizeof(uint32_t));
            uint32_t* new_front = (uint32_t*)kmalloc(needed * sizeof(uint32_t));
            
            if (new_back && new_front) {
                for (uint32_t i = 0; i < needed; i++) {
                    new_back[i] = 0x00000000;
                    new_front[i] = 0x00000000;
                }
                
                if (window->canvas_back) kfree(window->canvas_back);
                if (window->canvas_front) kfree(window->canvas_front);
                
                window->canvas_back = new_back;
                window->canvas_front = new_front;
                window->canvas_width = new_canvas_width;
                window->canvas_height = new_canvas_height;
                window->canvas_capacity = needed;
                window->canvas_swap_pending = 0;
            }
        }
    }
    
    wg_update_all_widgets(window);
    window->needs_redraw = 1;
    
    vesa_mark_dirty(mark_x(old_x - 5), mark_x(old_y - 5),
                    old_w + 10, old_h + 10);
    vesa_mark_dirty(mark_x(window->x - 5), mark_x(window->y - 5),
                    window->width + 10, window->height + 10);
}

void wm_end_resize(Window* window) {
    if (!IS_VALID_WINDOW_PTR(window)) return;
    
    window->resizing = 0;
    
    if (!window->maximized) {
        window->normal_x = window->x;
        window->normal_y = window->y;
        window->normal_width = window->width;
        window->normal_height = window->height;
        window->orig_x = window->x;
        window->orig_y = window->y;
        window->orig_width = window->width;
        window->orig_height = window->height;
    }
    
    if (window->on_resize) {
        window->on_resize(window);
    }
}

void wm_resize_window(Window* window, uint32_t width, uint32_t height) {
    if (!IS_VALID_WINDOW_PTR(window) || !window->resizable) return;
    if (window->minimized || window->maximized) return;
    if (wm_has_modal_child(window)) return;
    
    int32_t screen_width = gui_state.screen_width;
    int32_t screen_height = gui_state.screen_height - TASKBAR_HEIGHT;
    
    int32_t new_width = width;
    int32_t new_height = height;
    
    if (new_width < 100) new_width = 100;
    if (new_height < 100) new_height = 100;
    
    if (new_width > screen_width - 50) new_width = screen_width - 50;
    if (new_height > screen_height - 50) new_height = screen_height - 50;
    
    int32_t new_x = window->x;
    int32_t new_y = window->y;
    
    if (new_x + new_width > screen_width) {
        new_x = screen_width - new_width;
    }
    if (new_y + new_height > screen_height) {
        new_y = screen_height - new_height;
    }
    if (new_x < 0) new_x = 0;
    if (new_y < 0) new_y = 0;
    
    window->x = new_x;
    window->y = new_y;
    window->width = new_width;
    window->height = new_height;

    if (window->canvas_enabled) {
        uint32_t new_canvas_width = window->width;
        uint32_t new_canvas_height = window->height - window->title_height;
        
        uint32_t needed = new_canvas_width * new_canvas_height;
        if (needed <= window->canvas_capacity) {
            window->canvas_width = new_canvas_width;
            window->canvas_height = new_canvas_height;
            
            for (uint32_t i = 0; i < needed; i++) {
                if (window->canvas_back) window->canvas_back[i] = 0x00000000;
                if (window->canvas_front) window->canvas_front[i] = 0x00000000;
            }
            window->canvas_swap_pending = 0;
        } else {
            uint32_t* new_back = (uint32_t*)kmalloc(needed * sizeof(uint32_t));
            uint32_t* new_front = (uint32_t*)kmalloc(needed * sizeof(uint32_t));
            
            if (new_back && new_front) {
                for (uint32_t i = 0; i < needed; i++) {
                    new_back[i] = 0x00000000;
                    new_front[i] = 0x00000000;
                }
                
                if (window->canvas_back) kfree(window->canvas_back);
                if (window->canvas_front) kfree(window->canvas_front);
                
                window->canvas_back = new_back;
                window->canvas_front = new_front;
                window->canvas_width = new_canvas_width;
                window->canvas_height = new_canvas_height;
                window->canvas_capacity = needed;
                window->canvas_swap_pending = 0;
            }
        }
    }
    
    wg_update_all_widgets(window);
    
    if (window->on_resize) {
        window->on_resize(window);
    }

    window->needs_redraw = 1;
}

Window* wm_create_window(const char* title, uint32_t x, uint32_t y, 
                        uint32_t width, uint32_t height, uint8_t flags) {
    if (!gui_state.initialized) return NULL;
    if (gui_state.window_count >= 64) return NULL;
    if (width == 0 || height == 0) return NULL;
    
    int32_t screen_width = gui_state.screen_width;
    int32_t screen_height = gui_state.screen_height;
    
    int32_t new_x = x;
    int32_t new_y = y;
    
    if (new_x > screen_width - 100) new_x = screen_width - 100;
    if (new_y > screen_height - TASKBAR_HEIGHT - 100) new_y = screen_height - TASKBAR_HEIGHT - 100;
    if (new_x < 0) new_x = 0;
    if (new_y < 0) new_y = 0;
    
    int32_t new_width = width;
    int32_t new_height = height;
    
    if (new_width > screen_width - 50) new_width = screen_width - 50;
    if (new_height > screen_height - TASKBAR_HEIGHT - 50) new_height = screen_height - TASKBAR_HEIGHT - 50;
    
    Window* window = (Window*)kmalloc(sizeof(Window));
    if (!window) return NULL;
    
    memset(window, 0, sizeof(Window));

    window->id = gui_state.next_window_id++;
    window->x = new_x;
    window->y = new_y;
    window->width = new_width;
    window->height = new_height;
    if (flags & WINDOW_HAS_TITLE) {
        window->title_height = 25;
    } else {
        window->title_height = 0;
    }
    window->visible = 1;
    window->has_titlebar = (flags & WINDOW_HAS_TITLE) ? 1 : 0;
    window->z_index = gui_state.window_count;
    window->focused = 0;
    window->dragging = 0;
    window->resizing = 0;
    window->minimized = 0;
    window->maximized = 0;
    window->closable = (flags & WINDOW_CLOSABLE) ? 1 : 0;
    window->movable = (flags & WINDOW_MOVABLE) ? 1 : 0;
    window->resizable = (flags & WINDOW_RESIZABLE) ? 1 : 0;
    window->minimizable = (flags & WINDOW_MINIMIZABLE) ? 1 : 0;
    window->maximizable = (flags & WINDOW_MAXIMIZABLE) ? 1 : 0;
    window->needs_redraw = 1;
    window->transparent = (flags & WINDOW_TRANSPARENT) ? 1 : 0;
    if (flags & WINDOW_NO_TASKBAR) {
        window->in_taskbar = 0;
    } else {
        window->in_taskbar = 1;
    }
    window->is_resizing = 0;
    window->focused_widget = NULL;
    window->win_event_head = 0;
    window->win_event_tail = 0;
    window->win_event_count = 0;

    window->input_head = 0;
    window->input_tail = 0;
    window->input_count = 0;
    window->input_enabled = 1;

    window->modal = 0;
    window->modal_parent = 0;
    window->dialog_has_result = 0;
    window->dialog_result_size = 0;
    window->close_requested = 0;
    window->close_request_count = 0;
    window->close_request_first_ms = 0;
    window->close_request_last_ms = 0;
    
    window->orig_x = new_x;
    window->orig_y = new_y;
    window->orig_width = new_width;
    window->orig_height = new_height;
    
    window->normal_x = new_x;
    window->normal_y = new_y;
    window->normal_width = new_width;
    window->normal_height = new_height;
    
    window->orig_movable = window->movable;
    window->orig_resizable = window->resizable;
    
    if (title && title[0]) {
        uint32_t len = 0;
        while (title[len] && len < 63) len++;
        window->title = (char*)kmalloc(len + 1);
        if (window->title) {
            for (uint32_t i = 0; i < len; i++) window->title[i] = title[i];
            window->title[len] = '\0';
        } else {
            window->title = NULL;
        }
    } else {
        window->title = NULL;
    }
    
    gui_register_window(window);
    safe_add_window_to_list(window);
    gui_state.window_count++;
    
    if (window->in_taskbar) {
        taskbar_add_window(window);
    }
    
    if (!(flags & WINDOW_NO_FOCUS)) {
        wm_focus_window(window);
    }
    return window;
}

void wm_destroy_window(Window* window) {
    if (!window || window->id == 0) return;
    
    uint32_t window_id = window->id;

    int32_t mx = (int32_t)window->x - 5;
    if (mx < 0) mx = 0;
    int32_t my = (int32_t)window->y - 5;
    if (my < 0) my = 0;
    uint32_t mw = window->width + 14 + (uint32_t)((int32_t)window->x - mx);
    uint32_t mh = window->height + 14 + (uint32_t)((int32_t)window->y - my);

    vesa_restore_rect_from_cache(mx, my, mw, mh);
    vesa_mark_dirty((uint32_t)mx, (uint32_t)my, mw, mh);
    
    if (window->in_taskbar) {
        taskbar_remove_window(window);
    }
    
    if (gui_state.focused_window == window) {
        gui_state.focused_window = NULL;
    }
    
    if (gui_state.dragging_window == window) {
        gui_state.dragging_window = NULL;
    }
    
    if (gui_state.focus_widget && gui_state.focus_widget->parent_window == window) {
        gui_clear_focus();
    }
    
    if (window->on_close) {
        window->on_close(window);
    }
    
    Widget* widget = window->first_widget;
    while (widget) {
        Widget* next = widget->next;
        wg_destroy_widget(widget);
        widget = next;
    }
    window->first_widget = NULL;
    window->last_widget = NULL;
    
    if (window->title) {
        kfree(window->title);
        window->title = NULL;
    }

    if (window->canvas_back) {
        kfree(window->canvas_back);
        window->canvas_back = NULL;
    }
    if (window->canvas_front) {
        kfree(window->canvas_front);
        window->canvas_front = NULL;
    }
    window->canvas_width = 0;
    window->canvas_height = 0;
    window->canvas_capacity = 0;
    window->canvas_enabled = 0;
    window->canvas_swap_pending = 0;
    
    safe_remove_window_from_list(window);
    gui_unregister_window(window_id);
    
    if (gui_state.window_count > 0) {
        gui_state.window_count--;
    }
    
    window->id = 0;
    kfree(window);
    
    int32_t z = 0;
    Window* w = gui_state.first_window;
    while (w) {
        if (IS_VALID_WINDOW_PTR(w)) {
            w->z_index = z++;
            if (w->visible && !w->minimized) {
                w->needs_redraw = 1;
                int32_t ux = (int32_t)w->x - 5;
                if (ux < 0) ux = 0;
                int32_t uy = (int32_t)w->y - 5;
                if (uy < 0) uy = 0;
                uint32_t uw = w->width + 14 + (uint32_t)((int32_t)w->x - ux);
                uint32_t uh = w->height + 14 + (uint32_t)((int32_t)w->y - uy);
                vesa_mark_dirty((uint32_t)ux, (uint32_t)uy, uw, uh);
            }
        }
        w = w->next;
    }
}

void wm_bring_to_front(Window* window) {
    if (!IS_VALID_WINDOW_PTR(window) || !gui_state.first_window) return;
    if (!window->in_taskbar && window->owner_pid != 0 && !window->modal) return;
    if (window == gui_state.last_window && !window->modal &&
        !wm_has_modal_child(window)) return;

    safe_remove_window_from_list(window);
    safe_add_window_to_list(window);

    Window* child = NULL;
    Window* w = gui_state.first_window;
    while (w) {
        if (IS_VALID_WINDOW_PTR(w) && w != window &&
            w->modal && w->visible && !w->minimized &&
            w->owner_pid == window->owner_pid) {
            Window* p = w;
            while (p && p->modal_parent) {
                if (p->modal_parent == window->id) { child = w; break; }
                Window* pp = gui_get_window_by_id(p->modal_parent);
                if (!pp) break;
                p = pp;
            }
            if (child) break;
        }
        w = w->next;
    }
    if (child && child != gui_state.last_window) {
        safe_remove_window_from_list(child);
        safe_add_window_to_list(child);
    }

    int32_t z = 0;
    Window* it = gui_state.first_window;
    while (it) {
        if (IS_VALID_WINDOW_PTR(it)) {
            it->z_index = z++;
            it->needs_redraw = 1;
            if (it->visible && !it->minimized) {
               vesa_mark_dirty(mark_x(it->x - 5), mark_x(it->y - 5),
                              it->width + 10, it->height + 10);
            }
        }
        it = it->next;
    }
}

void wm_focus_window(Window* window) {
    if (!IS_VALID_WINDOW_PTR(window)) return;

    if (window->minimized) {
        wm_restore_window(window);
    }

    Window* active_modal = NULL;
    Window* w = gui_state.first_window;
    while (w) {
        if (IS_VALID_WINDOW_PTR(w) && w->modal && w->visible && !w->minimized &&
            w->owner_pid == window->owner_pid) {
            active_modal = w;
            break;
        }
        w = w->next;
    }

    if (active_modal && active_modal != window) {
        Window* root = window;
        while (root && root->modal_parent) {
            Window* p = gui_get_window_by_id(root->modal_parent);
            if (!p) break;
            root = p;
        }
        if (root != active_modal) {
            window = active_modal;
        }
    }

    if (gui_state.focused_window &&
        IS_VALID_WINDOW_PTR(gui_state.focused_window) &&
        gui_state.focused_window != window) {
        gui_state.focused_window->focused = 0;
        gui_state.focused_window->needs_redraw = 1;
    }

    gui_state.focused_window = window;
    window->focused = 1;
    window->needs_redraw = 1;

    wm_bring_to_front(window);

    if (window->on_focus) {
        window->on_focus(window);
    }

    if (window->in_taskbar) {
        taskbar_update_window(window);
    }
    vesa_mark_dirty(mark_x(window->x - 5), mark_x(window->y - 5),
                    window->width + 10, window->height + 10);
}

Window* wm_get_focused_window(void) {
    if (gui_state.focused_window && IS_VALID_WINDOW_PTR(gui_state.focused_window)) {
        return gui_state.focused_window;
    }
    return NULL;
}

Window* wm_find_window_at(uint32_t x, uint32_t y) {
    Window* window = gui_state.last_window;
    Window* hit = NULL;

    while (window) {
        if (IS_VALID_WINDOW_PTR(window) &&
            window->visible && !window->minimized) {
            if (point_in_rect(x, y, window->x, window->y,
                              window->width, window->height)) {
                hit = window;
                break;
            }
        }
        window = window->prev;
    }

    if (!hit) return NULL;

    if (hit->modal) return hit;

    Window* modal_for_pid = NULL;
    Window* w = gui_state.first_window;
    while (w) {
        if (IS_VALID_WINDOW_PTR(w) && w->modal && w->visible && !w->minimized &&
            w->owner_pid == hit->owner_pid) {
            modal_for_pid = w;
            break;
        }
        w = w->next;
    }
    if (modal_for_pid) return modal_for_pid;

    return hit;
}

void wm_move_window(Window* window, int32_t x, int32_t y) {
    if (!IS_VALID_WINDOW_PTR(window) || !window->movable || window->minimized || window->maximized) return;
    if (wm_has_modal_child(window)) return;
    
    int32_t screen_width = gui_state.screen_width;
    int32_t screen_height = gui_state.screen_height - TASKBAR_HEIGHT;
    int32_t win_width = window->width;
    int32_t win_height = window->height;
    
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > screen_width - win_width) x = screen_width - win_width;
    if (y > screen_height - win_height) y = screen_height - win_height;
    
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    
    int32_t old_x = window->x;
    int32_t old_y = window->y;
    int32_t delta_x = x - window->x;
    int32_t delta_y = y - window->y;
    
    if (delta_x == 0 && delta_y == 0) return;
    
    Widget* widget = window->first_widget;
    while (widget) {
        if (!widget->use_relative) {
            widget->x += delta_x;
            widget->y += delta_y;
        } else {
            wg_update_position(widget);
        }
        widget->needs_redraw = 1;
        widget = widget->next;
    }
    
    window->x = x;
    window->y = y;
    
    if (!window->maximized) {
        window->normal_x = x;
        window->normal_y = y;
        window->orig_x = x;
        window->orig_y = y;
    }
    
    window->needs_redraw = 1;
    
    vesa_mark_dirty(mark_x(old_x - 5), mark_x(old_y - 5),
                    (uint32_t)(win_width + 10), (uint32_t)(win_height + 10));
    vesa_mark_dirty(mark_x(x - 5), mark_x(y - 5),
                    (uint32_t)(win_width + 10), (uint32_t)(win_height + 10));
}

void wm_close_window(Window* window) {
    if (!window || window->id == 0) return;

    uint32_t owner_pid = window->owner_pid;
    uint32_t win_id = window->id;

    int32_t mx = (int32_t)window->x - 6;
    if (mx < 0) mx = 0;
    int32_t my = (int32_t)window->y - 6;
    if (my < 0) my = 0;
    uint32_t mw = window->width + 16 + (uint32_t)((int32_t)window->x - mx);
    uint32_t mh = window->height + 16 + (uint32_t)((int32_t)window->y - my);

    uint8_t was_focused = (gui_state.focused_window == window) ? 1 : 0;

    safe_remove_window_from_list(window);
    gui_unregister_window(win_id);

    if (window->in_taskbar) {
        taskbar_remove_window(window);
    }

    if (gui_state.focused_window == window) {
        gui_state.focused_window = NULL;
    }

    if (gui_state.dragging_window == window) {
        gui_state.dragging_window = NULL;
    }

    if (gui_state.focus_widget && gui_state.focus_widget->parent_window == window) {
        gui_clear_focus();
    }

    Widget* widget = window->first_widget;
    while (widget) {
        Widget* next = widget->next;
        wg_destroy_widget(widget);
        widget = next;
    }
    window->first_widget = NULL;
    window->last_widget = NULL;

    if (window->title) {
        kfree(window->title);
        window->title = NULL;
    }

    if (window->canvas_back) {
        kfree(window->canvas_back);
        window->canvas_back = NULL;
    }
    if (window->canvas_front) {
        kfree(window->canvas_front);
        window->canvas_front = NULL;
    }
    window->canvas_width = 0;
    window->canvas_height = 0;
    window->canvas_capacity = 0;
    window->canvas_enabled = 0;
    window->canvas_swap_pending = 0;

    window->id = 0;
    kfree(window);

    if (gui_state.window_count > 0) {
        gui_state.window_count--;
    }

    vesa_restore_rect_from_cache(mx, my, mw, mh);

    int32_t z = 0;
    Window* w = gui_state.first_window;
    while (w) {
        if (IS_VALID_WINDOW_PTR(w)) {
            w->z_index = z++;
            if (w->visible && !w->minimized) {
                w->needs_redraw = 1;
            }
        }
        w = w->next;
    }

    if (was_focused && gui_state.last_window && IS_VALID_WINDOW_PTR(gui_state.last_window) &&
        gui_state.last_window->visible && !gui_state.last_window->minimized) {
        wm_focus_window(gui_state.last_window);
    }

    vesa_mark_dirty((uint32_t)mx, (uint32_t)my, mw, mh);
    w = gui_state.first_window;
    while (w) {
        if (IS_VALID_WINDOW_PTR(w) && w->visible && !w->minimized) {
            int32_t ux = (int32_t)w->x - 6;
            if (ux < 0) ux = 0;
            int32_t uy = (int32_t)w->y - 6;
            if (uy < 0) uy = 0;
            uint32_t uw = w->width + 16 + (uint32_t)((int32_t)w->x - ux);
            uint32_t uh = w->height + 16 + (uint32_t)((int32_t)w->y - uy);
            vesa_mark_dirty((uint32_t)ux, (uint32_t)uy, uw, uh);
        }
        w = w->next;
    }

    if (owner_pid > 0) {
        wm_kill_process_if_no_windows(owner_pid);
    }
}

void wm_maximize_window(Window* window) {
    if (!IS_VALID_WINDOW_PTR(window) || window->maximized || !window->maximizable) return;
    if (wm_has_modal_child(window)) return;
    
    vesa_mark_dirty(mark_x(window->x - 5), mark_x(window->y - 5),
                    window->width + 10, window->height + 10);
    
    window->normal_x = window->x;
    window->normal_y = window->y;
    window->normal_width = window->width;
    window->normal_height = window->height;
    
    window->orig_movable = window->movable;
    window->orig_resizable = window->resizable;
    
    window->x = 0;
    window->y = 0;
    window->width = gui_state.screen_width;
    window->height = gui_state.screen_height - TASKBAR_HEIGHT;
    
    window->maximized = 1;
    window->movable = 0;
    window->resizable = 0;
    
    if (window->canvas_enabled) {
        uint32_t new_canvas_width = window->width;
        uint32_t new_canvas_height = window->height - window->title_height;
        
        uint32_t needed = new_canvas_width * new_canvas_height;
        if (needed <= window->canvas_capacity) {
            window->canvas_width = new_canvas_width;
            window->canvas_height = new_canvas_height;
            
            for (uint32_t i = 0; i < needed; i++) {
                if (window->canvas_back) window->canvas_back[i] = 0x00000000;
                if (window->canvas_front) window->canvas_front[i] = 0x00000000;
            }
            window->canvas_swap_pending = 0;
        } else {
            uint32_t* new_back = (uint32_t*)kmalloc(needed * sizeof(uint32_t));
            uint32_t* new_front = (uint32_t*)kmalloc(needed * sizeof(uint32_t));
            
            if (new_back && new_front) {
                for (uint32_t i = 0; i < needed; i++) {
                    new_back[i] = 0x00000000;
                    new_front[i] = 0x00000000;
                }
                
                if (window->canvas_back) kfree(window->canvas_back);
                if (window->canvas_front) kfree(window->canvas_front);
                
                window->canvas_back = new_back;
                window->canvas_front = new_front;
                window->canvas_width = new_canvas_width;
                window->canvas_height = new_canvas_height;
                window->canvas_capacity = needed;
                window->canvas_swap_pending = 0;
            }
        }
    }
    
    wg_update_all_widgets(window);
    window->needs_redraw = 1;
    
    vesa_mark_dirty(mark_x(window->x - 5), mark_x(window->y - 5),
                    window->width + 10, window->height + 10);
    
    if (window->on_maximize) {
        window->on_maximize(window);
    }
}

void wm_minimize_window(Window* window) {
    if (!IS_VALID_WINDOW_PTR(window) || !window->minimizable || window->minimized) return;
    if (wm_has_modal_child(window)) return;
    
    uint8_t was_maximized = window->maximized;
    
    if (was_maximized) {
        window->orig_x = window->normal_x;
        window->orig_y = window->normal_y;
        window->orig_width = window->normal_width;
        window->orig_height = window->normal_height;
    } else {
        window->orig_x = window->x;
        window->orig_y = window->y;
        window->orig_width = window->width;
        window->orig_height = window->height;
    }
    
    {
        int32_t mx = (int32_t)window->x - 5; if (mx < 0) mx = 0;
        int32_t my = (int32_t)window->y - 5; if (my < 0) my = 0;
        vesa_mark_dirty((uint32_t)mx, (uint32_t)my,
                        window->width + 10 + (window->x - mx),
                        window->height + 10 + (window->y - my));
    }
    
    window->visible = 0;
    window->minimized = 1;
    window->needs_redraw = 1;
    
    if (gui_state.focused_window == window) {
        window->focused = 0;
        gui_state.focused_window = NULL;
        
        Window* new_focus = NULL;
        Window* w = gui_state.first_window;
        while (w) {
            if (IS_VALID_WINDOW_PTR(w) && w != window && !w->minimized) {
                new_focus = w;
                break;
            }
            w = w->next;
        }
        
        if (new_focus) {
            wm_focus_window(new_focus);
        }
    }
    
    if (gui_state.focus_widget && gui_state.focus_widget->parent_window == window) {
        gui_clear_focus();
    }
    
    if (window->on_minimize) {
        window->on_minimize(window);
    }
    
    if (window->in_taskbar) {
        taskbar_update_window(window);
    }
}

void wm_restore_window(Window* window) {
    if (!IS_VALID_WINDOW_PTR(window)) return;
    
    if (window->minimized) {
        window->visible = 1;
        window->minimized = 0;
        
        window->x = window->orig_x;
        window->y = window->orig_y;
        window->width = window->orig_width;
        window->height = window->orig_height;
        
        if (window->normal_width == gui_state.screen_width && 
            window->normal_height == gui_state.screen_height - TASKBAR_HEIGHT) {
            window->maximized = 1;
            window->movable = 0;
            window->resizable = 0;
        } else {
            window->maximized = 0;
            window->movable = window->orig_movable;
            window->resizable = window->orig_resizable;
        }
        
        if (window->canvas_enabled) {
            uint32_t new_canvas_width = window->width;
            uint32_t new_canvas_height = window->height - window->title_height;
            
            uint32_t needed = new_canvas_width * new_canvas_height;
            if (needed <= window->canvas_capacity) {
                window->canvas_width = new_canvas_width;
                window->canvas_height = new_canvas_height;
                
                for (uint32_t i = 0; i < needed; i++) {
                    if (window->canvas_back) window->canvas_back[i] = 0x00000000;
                    if (window->canvas_front) window->canvas_front[i] = 0x00000000;
                }
                window->canvas_swap_pending = 0;
            }
        }
        
        wg_update_all_widgets(window);
        
        if (window->on_restore) {
            window->on_restore(window);
        }
        
        serial_puts("[WM] Window restored from minimized\n");
    }
    else if (window->maximized) {
        {
            int32_t mx = (int32_t)window->x - 5; if (mx < 0) mx = 0;
            int32_t my = (int32_t)window->y - 5; if (my < 0) my = 0;
            vesa_mark_dirty((uint32_t)mx, (uint32_t)my,
                            window->width + 10 + (window->x - mx),
                            window->height + 10 + (window->y - my));
        }
        
        window->x = window->normal_x;
        window->y = window->normal_y;
        window->width = window->normal_width;
        window->height = window->normal_height;
        
        window->maximized = 0;
        window->movable = window->orig_movable;
        window->resizable = window->orig_resizable;
        
        if (window->canvas_enabled) {
            uint32_t new_canvas_width = window->width;
            uint32_t new_canvas_height = window->height - window->title_height;
            
            uint32_t needed = new_canvas_width * new_canvas_height;
            if (needed <= window->canvas_capacity) {
                window->canvas_width = new_canvas_width;
                window->canvas_height = new_canvas_height;
                
                for (uint32_t i = 0; i < needed; i++) {
                    if (window->canvas_back) window->canvas_back[i] = 0x00000000;
                    if (window->canvas_front) window->canvas_front[i] = 0x00000000;
                }
                window->canvas_swap_pending = 0;
            }
        }
        
        wg_update_all_widgets(window);
        
        if (window->on_restore) {
            window->on_restore(window);
        }
    }
    else {
        return;
    }
    
    {
        int32_t mx = (int32_t)window->x - 5; if (mx < 0) mx = 0;
        int32_t my = (int32_t)window->y - 5; if (my < 0) my = 0;
        vesa_mark_dirty((uint32_t)mx, (uint32_t)my,
                        window->width + 10 + (window->x - mx),
                        window->height + 10 + (window->y - my));
    }
    
    if (window->in_taskbar) {
        taskbar_update_window(window);
    }
    
    window->needs_redraw = 1;
    wm_focus_window(window);
}

static void wm_destroy_modal_children(Window* parent) {
    if (!parent) return;
    uint32_t parent_id = parent->id;

    Window* w = gui_state.first_window;
    while (w) {
        Window* next = w->next;
        if (IS_VALID_WINDOW_PTR(w) && w != parent &&
            w->modal && w->modal_parent == parent_id) {
            wm_destroy_modal_children(w);
            w->owner_pid = 0;
            wm_close_window(w);
        }
        w = next;
    }
}

void wm_destroy_windows_by_pid(uint32_t pid) {
    if (pid == 0) return;

    while (1) {
        Window* target = NULL;
        Window* window = gui_state.first_window;

        while (window) {
            if (IS_VALID_WINDOW_PTR(window) && window->id != 0 && window->owner_pid == pid) {
                target = window;
                break;
            }
            window = window->next;
        }

        if (!target) break;

        wm_destroy_modal_children(target);

        if (IS_VALID_WINDOW_PTR(target) && target->id != 0 && target->owner_pid == pid) {
            target->owner_pid = 0;
            wm_close_window(target);
        }
    }
}

void wm_kill_process_if_no_windows(uint32_t pid) {
    if (pid == 0) return;

    Window* w = gui_state.first_window;
    while (w) {
        if (IS_VALID_WINDOW_PTR(w) && w->owner_pid == pid) {
            return;
        }
        w = w->next;
    }

    serial_puts("[WM] Killing PID ");
    serial_puts_num(pid);
    serial_puts(" (no windows left)\n");
    task_kill_by_pid(pid);
}

static Window* wm_not_responding_dialog = NULL;
static uint32_t wm_not_responding_pid = 0;
static uint32_t wm_not_responding_window_id = 0;

typedef struct {
    uint32_t pid;
    uint32_t window_id;
} wm_nr_ctx_t;

static void wm_nr_wait_cb(Widget* widget, void* userdata) {
    (void)widget;
    (void)userdata;

    Window* win = gui_get_window_by_id(wm_not_responding_window_id);
    if (win) {
        win->close_requested = 0;
        win->close_request_count = 0;
        win->close_request_first_ms = 0;
        win->close_request_last_ms = 0;
    }

    if (wm_not_responding_dialog && IS_VALID_WINDOW_PTR(wm_not_responding_dialog)) {
        Window* dlg = wm_not_responding_dialog;
        wm_not_responding_dialog = NULL;
        wm_not_responding_pid = 0;
        wm_not_responding_window_id = 0;
        wm_close_window(dlg);
    }
}

static void wm_nr_kill_cb(Widget* widget, void* userdata) {
    (void)widget;
    (void)userdata;

    uint32_t pid = wm_not_responding_pid;

    if (wm_not_responding_dialog && IS_VALID_WINDOW_PTR(wm_not_responding_dialog)) {
        Window* dlg = wm_not_responding_dialog;
        wm_not_responding_dialog = NULL;
        wm_not_responding_pid = 0;
        wm_not_responding_window_id = 0;
        wm_close_window(dlg);
    }

    if (pid > 0) {
        serial_puts("[WM] Force killing PID ");
        serial_puts_num(pid);
        serial_puts(" (not responding)\n");
        task_kill_by_pid(pid);
    }
}

void wm_show_not_responding_dialog(uint32_t pid, uint32_t window_id) {
    if (pid == 0) return;

    if (wm_not_responding_dialog && IS_VALID_WINDOW_PTR(wm_not_responding_dialog)) {
        if (wm_not_responding_pid == pid) {
            return;
        }
        Window* old = wm_not_responding_dialog;
        wm_not_responding_dialog = NULL;
        wm_not_responding_pid = 0;
        wm_not_responding_window_id = 0;
        wm_close_window(old);
    }

    int32_t sw = gui_state.screen_width;
    int32_t sh = gui_state.screen_height;
    uint32_t w = 380;
    uint32_t h = 150;
    int32_t x = (sw - (int32_t)w) / 2;
    int32_t y = (sh - (int32_t)h) / 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    Window* dlg = wm_create_window(L("wm.not_responding.title"),
                                   x, y, w, h,
                                   WINDOW_CLOSABLE | WINDOW_MOVABLE |
                                   WINDOW_HAS_TITLE | WINDOW_NO_TASKBAR);
    if (!dlg) return;

    dlg->owner_pid = 0;

    wg_create_label(dlg, L("wm.not_responding.line1"), 0.05f, 0.15f);
    wg_create_label(dlg, L("wm.not_responding.line2"), 0.05f, 0.32f);

    Widget* wait_btn = wg_create_button(dlg, L("wm.btn.wait"),
                                        0.08f, 0.62f, 0.38f, 0.22f,
                                        wm_nr_wait_cb, NULL);
    Widget* kill_btn = wg_create_button(dlg, L("wm.btn.close"),
                                        0.54f, 0.62f, 0.38f, 0.22f,
                                        wm_nr_kill_cb, NULL);

    (void)wait_btn;
    (void)kill_btn;

    wm_not_responding_dialog = dlg;
    wm_not_responding_pid = pid;
    wm_not_responding_window_id = window_id;

    wm_focus_window(dlg);
    gui_force_redraw();

    serial_puts("[WM] Not-responding dialog for PID ");
    serial_puts_num(pid);
    serial_puts(" (win ");
    serial_puts_num(window_id);
    serial_puts(")\n");
}

void wm_request_close(Window* window) {
    if (!IS_VALID_WINDOW_PTR(window)) return;

    if (window->owner_pid == 0) {
        wm_close_window(window);
        return;
    }

    if (window->modal) {
        wm_close_window(window);
        return;
    }

    if (wm_has_modal_child(window)) {
        return;
    }

    uint32_t now_ms = timer_get_ticks() * 10;

    if (!window->close_requested) {
        window->close_requested = 1;
        window->close_request_count = 0;
        window->close_request_first_ms = now_ms;
        window->close_request_last_ms = now_ms;
    }

    if (window->close_request_last_ms != 0 &&
        now_ms - window->close_request_last_ms > 3000) {
        window->close_request_count = 0;
        window->close_request_first_ms = now_ms;
    }

    window->close_request_count++;
    window->close_request_last_ms = now_ms;

    event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = POZ_EVENT_WINDOW_CLOSE_REQUEST;
    ev.data1 = window->id;
    ev.data2 = 0;
    ev.timestamp = timer_get_ticks();
    wm_post_to_window(window, ev);

    if (window->close_request_count >= 3) {
        window->close_request_count = 0;
        window->close_request_first_ms = 0;
        window->close_request_last_ms = 0;
        wm_show_not_responding_dialog(window->owner_pid, window->id);
    }
}

void wm_post_to_window(Window* win, event_t ev) {
    if (!win) return;
    uint32_t flags;
    asm volatile("pushf; pop %0; cli" : "=r"(flags) :: "memory");
    if (win->win_event_count >= WIN_EVENT_QUEUE_SIZE) {
        win->win_event_head = (win->win_event_head + 1) % WIN_EVENT_QUEUE_SIZE;
        win->win_event_count--;
    }
    win->win_events[win->win_event_tail] = ev;
    win->win_event_tail = (win->win_event_tail + 1) % WIN_EVENT_QUEUE_SIZE;
    win->win_event_count++;
    if (flags & 0x200) asm volatile("sti" ::: "memory");
}

void wm_push_input_event(Window* win, input_event_t ev) {
    if (!win || !win->input_enabled) return;
    uint32_t flags;
    asm volatile("pushf; pop %0; cli" : "=r"(flags) :: "memory");
    if (win->input_count >= 128) {
        win->input_head = (win->input_head + 1) % 128;
        win->input_count--;
    }
    win->input_queue[win->input_tail] = ev;
    win->input_tail = (win->input_tail + 1) % 128;
    win->input_count++;
    if (flags & 0x200) asm volatile("sti" ::: "memory");
}

void wm_cleanup_all_windows(void) {
    serial_puts("[WM] Starting full cleanup...\n");
    
    uint32_t freed_windows = 0;
    uint32_t freed_widgets = 0;
    
    Window* window = gui_state.first_window;
    while (window) {
        Window* next_window = window->next;
        
        if (IS_VALID_WINDOW_PTR(window) && window->id != 0) {
            Widget* widget = window->first_widget;
            while (widget) {
                freed_widgets++;
                widget = widget->next;
            }
            
            wm_destroy_window(window);
            freed_windows++;
        }
        
        window = next_window;
    }
    
    serial_puts("[WM] Cleanup complete: freed ");
    serial_puts_num(freed_windows);
    serial_puts(" windows and ");
    serial_puts_num(freed_widgets);
    serial_puts(" widgets\n");
    
    gui_state.first_window = NULL;
    gui_state.last_window = NULL;
    gui_state.focused_window = NULL;
    gui_state.focus_widget = NULL;
    gui_state.window_count = 0;
    gui_state.dragging_window = NULL;
}

int wm_set_modal(uint32_t window_id, uint32_t parent_id) {
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    if (parent_id != 0) {
        Window* parent = gui_get_window_by_id(parent_id);
        if (!parent) return -2;
        win->modal_parent = parent_id;
    } else {
        win->modal_parent = 0;
    }
    win->modal = (win->modal_parent != 0) ? 1 : 0;
    win->needs_redraw = 1;
    return 0;
}

void wm_dump_info(void) {
    serial_puts("\n=== WINDOW MANAGER INFO ===\n");
    serial_puts("Total windows: ");
    serial_puts_num(gui_state.window_count);
    serial_puts("\n");
    
    serial_puts("Focused window: ");
    if (gui_state.focused_window && IS_VALID_WINDOW_PTR(gui_state.focused_window) && 
        gui_state.focused_window->title) {
        serial_puts(gui_state.focused_window->title);
        serial_puts(" (ID: ");
        serial_puts_num(gui_state.focused_window->id);
        serial_puts(")");
        if (gui_state.focused_window->minimized) serial_puts(" [MINIMIZED]");
        if (gui_state.focused_window->maximized) serial_puts(" [MAXIMIZED]");
    } else {
        serial_puts("None");
    }
    serial_puts("\n");
    
    serial_puts("Focused widget: ");
    if (gui_state.focus_widget && gui_state.focus_widget->text) {
        serial_puts(gui_state.focus_widget->text);
    } else {
        serial_puts("None");
    }
    serial_puts("\n");
    
    Window* window = gui_state.first_window;
    while (window) {
        if (IS_VALID_WINDOW_PTR(window)) {
            serial_puts("  [");
            serial_puts_num(window->z_index);
            serial_puts("] ");
            if (window->title) serial_puts(window->title);
            serial_puts(" (ID:");
            serial_puts_num(window->id);
            serial_puts(") ");
            serial_puts_num(window->width);
            serial_puts("x");
            serial_puts_num(window->height);
            serial_puts(" ");
            if (window->minimized) serial_puts("[MIN] ");
            if (window->maximized) serial_puts("[MAX] ");
            if (window->focused) serial_puts("[F] ");
            if (window->resizing) serial_puts("[RESIZE] ");
            if (window->modal) serial_puts("[MODAL] ");
            serial_puts("\n");
        }
        window = window->next;
    }
    serial_puts("============================\n");
}