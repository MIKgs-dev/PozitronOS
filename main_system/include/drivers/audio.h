#ifndef DRIVERS_AUDIO_H
#define DRIVERS_AUDIO_H

#include <stdint.h>
#include "kernel/drivermgr.h"
#include "kernel/task.h"

#define AUDIO_MAGIC             0x4155444F
#define AUDIO_MAX_STREAMS       8
#define AUDIO_INVALID_HANDLE   -1

typedef struct audio_device {
    uint32_t magic;
    driver_connector_t* conn;

    uint32_t period_bytes;
    uint32_t num_periods;
    uint32_t ring_size;
    uint32_t buffer_alignment;

    audio_format_t hw_format;

    uint8_t* mix_buf;

    volatile uint32_t device_periods_ready;
    volatile uint32_t device_periods_free;
    volatile uint32_t mix_pending;

    uint8_t active_stream;
    uint8_t volume;

    struct audio_stream {
        uint8_t in_use;
        uint8_t running;
        uint32_t owner_pid;
        uint32_t rate;
        uint8_t channels;
        uint8_t bits;
        audio_sample_format_t  sample_format;
        audio_channel_layout_t layout;

        uint8_t* ring;

        uint32_t ring_rd;
        uint32_t ring_wr;

        volatile uint32_t periods_ready;
        volatile uint32_t periods_free;

        uint32_t resample_pos;
        uint32_t resample_step;

        task_t* waiting_task;
        uint8_t stream_volume;
    } streams[AUDIO_MAX_STREAMS];

    void* priv;
} audio_device_t;

void audio_init(void);
int audio_is_available(void);

int  audio_register_device(driver_connector_t* conn);
int  audio_unregister_device(driver_connector_t* conn);

int  audio_open(uint32_t rate, uint8_t channels, uint8_t bits);
int  audio_open_ex(uint32_t rate, uint8_t channels, uint8_t bits,
                   audio_format_t* actual_out);

int  audio_write(int handle, const void* data, uint32_t size);
int  audio_get_free(int handle);
int  audio_close(int handle);

void audio_period_done(void);
void audio_mixer_poll(void);
void audio_close_for_pid(uint32_t pid);

uint32_t audio_get_min_period(int handle);

int  audio_set_stream_volume(int handle, uint8_t vol);
int  audio_get_stream_volume(int handle);

void audio_set_master_volume(uint8_t vol);
uint8_t audio_get_master_volume(void);

#endif