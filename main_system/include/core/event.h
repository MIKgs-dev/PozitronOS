#ifndef CORE_EVENT_H
#define CORE_EVENT_H

#include <stdint.h>

typedef enum {
    EVENT_NONE = 0,
    EVENT_KEY_PRESS,
    EVENT_KEY_RELEASE,
    EVENT_KEY_MODIFIER,
    EVENT_MOUSE_MOVE,
    EVENT_MOUSE_CLICK,
    EVENT_MOUSE_RELEASE,
    EVENT_MOUSE_WHEEL,
    EVENT_TIMER_TICK,
    EVENT_USB_DEVICE_ATTACH,
    EVENT_USB_DEVICE_DETACH,
    EVENT_USB_MSC_ATTACH,
    EVENT_USB_MSC_DETACH,
    EVENT_QUIT,
    
    EVENT_TEXT_INPUT,
    EVENT_FOCUS_CHANGE,
    EVENT_WINDOW_CLOSE,
    EVENT_WINDOW_MINIMIZE,
    EVENT_WINDOW_MAXIMIZE,
    EVENT_WINDOW_RESTORE,
    EVENT_SCROLL,
    EVENT_DRAG_START,
    EVENT_DRAG,
    EVENT_DRAG_END,

    EVENT_POWER_BUTTON,
    EVENT_LAYOUT_CHANGE
} event_type_t;

typedef struct {
    event_type_t type;
    uint32_t data1;
    uint32_t data2;
    uint32_t timestamp;
    
    union {
        struct {
            uint32_t x, y;
            uint32_t delta;
            uint8_t button;
        } mouse;
        struct {
            uint8_t scancode;
            uint8_t modifiers;
            uint32_t codepoint;
        } key;
        struct {
            uint32_t from_id;
            uint32_t to_id;
        } focus;
        struct {
            uint32_t window_id;
            uint32_t widget_id;
        } target;
        struct {
            char from_code[8];
            char to_code[8];
        } layout;
    };
} event_t;

#define POZ_EVENT_KEY_DOWN    100
#define POZ_EVENT_KEY_UP      101
#define POZ_EVENT_MOUSE_MOVE  102
#define POZ_EVENT_MOUSE_BUTTON 103
#define POZ_EVENT_MOUSE_WHEEL 104
#define POZ_EVENT_FS_CHANGE   105
#define POZ_EVENT_CLIPBOARD_CHANGE 106

#define POZ_MOD_SHIFT   0x01
#define POZ_MOD_CTRL    0x02
#define POZ_MOD_ALT     0x04
#define POZ_MOD_CAPS    0x08
#define POZ_MOD_NUM     0x10
#define POZ_MOD_SUPER   0x20
#define POZ_MOD_SCROLL  0x40
#define POZ_MOD_ALTGR   0x80

typedef struct {
    uint32_t type;
    uint32_t window_id;
    uint32_t timestamp;
    union {
        struct {
            uint8_t scancode;
            uint8_t modifiers;
            uint32_t codepoint;
        } key;
        struct {
            int32_t x;
            int32_t y;
            int32_t delta_x;
            int32_t delta_y;
            uint8_t buttons;
            int8_t wheel;
        } mouse;
        struct {
            uint32_t watch_id;
        } fs;
    };
} input_event_t;

#define EVENT_PACK_MOUSE(x, y, btn) ( \
    ((uint32_t)((int16_t)(x) & 0xFFFF)) | \
    (((uint32_t)((int16_t)(y) & 0xFFFF)) << 16) | \
    (((uint32_t)(btn) & 0xFF)) << 24) \
)

#define EVENT_UNPACK_X(data) ((int16_t)((data) & 0xFFFF))
#define EVENT_UNPACK_Y(data) ((int16_t)(((data) >> 16) & 0xFFFF))
#define EVENT_UNPACK_BUTTON(data) (((data) >> 24) & 0xFF)

void event_init(void);
void event_post(event_t event);
int event_poll(event_t* event);
int event_available(void);
void event_clear(void);

#endif