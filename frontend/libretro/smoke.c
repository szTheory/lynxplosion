/* SPDX-License-Identifier: Apache-2.0 */
#include "libretro.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool press_a;
static bool audible;
static unsigned video_calls;
static unsigned input_polls;
static size_t audio_frames;
static uint32_t video_hash;
static bool guest_stopped_logged;

/* The adapter emits its only guest-stop warning through the log interface.
   Capturing it is what proves the guest advanced: retro_run still calls
   video_refresh after guest_stopped is set, so video_calls alone cannot. */
static void log_printf(enum retro_log_level level, const char *fmt, ...)
{
    (void)level;
    char text[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    if (strstr(text, "guest stopped") != NULL) {
        guest_stopped_logged = true;
    }
}

static retro_log_printf_t log_callback = log_printf;

static void require(bool condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "libretro smoke: %s\n", message);
        exit(EXIT_FAILURE);
    }
}

static bool environment(unsigned command, void *data)
{
    if (command == RETRO_ENVIRONMENT_SET_PIXEL_FORMAT) {
        return *(const enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_XRGB8888;
    }
    if (command == RETRO_ENVIRONMENT_GET_LOG_INTERFACE) {
        struct retro_log_callback *callback = data;
        callback->log = log_callback;
        return true;
    }
    return false;
}

static void video(const void *data, unsigned width, unsigned height, size_t pitch)
{
    const uint8_t *bytes = data;
    require(data && width == 160 && height == 102 && pitch == 160 * 4, "invalid video");
    video_hash = UINT32_C(2166136261);
    for (size_t i = 0; i < height * pitch; ++i) {
        video_hash = (video_hash ^ bytes[i]) * UINT32_C(16777619);
    }
    ++video_calls;
}

static size_t audio(const int16_t *samples, size_t count)
{
    audio_frames += count;
    for (size_t i = 0; i < 2 * count; ++i) {
        audible |= samples[i] != 0;
    }
    return count;
}

static void poll_input(void) { ++input_polls; }

static int16_t input(unsigned port, unsigned device, unsigned index, unsigned id)
{
    return port == 0 && device == RETRO_DEVICE_JOYPAD && index == 0 &&
           id == RETRO_DEVICE_ID_JOYPAD_A && press_a;
}

static void run_frames(unsigned frames)
{
    for (unsigned i = 0; i < frames; ++i) {
        retro_run();
    }
}

/* Read the exact demo size instead of refusing anything above UINT16_MAX. The
   adapter accepts .bll and .lnx content; the first four bytes choose the path
   only to select the smoke assertions, never the adapter's own dispatch. */
static uint8_t *read_demo(const char *path, size_t *size_out)
{
    FILE *file = fopen(path, "rb");
    require(file != NULL, "cannot open project demo");
    require(fseek(file, 0, SEEK_END) == 0, "cannot seek demo");
    const long end = ftell(file);
    require(end > 0, "cannot size demo");
    require(fseek(file, 0, SEEK_SET) == 0, "cannot rewind demo");
    const size_t size = (size_t)end;
    uint8_t *bytes = malloc(size);
    require(bytes != NULL, "cannot allocate demo");
    require(fread(bytes, 1, size, file) == size, "cannot read complete demo");
    require(!ferror(file), "cannot read complete demo");
    require(fclose(file) == 0, "cannot close demo");
    *size_out = size;
    return bytes;
}

int main(int argc, char **argv)
{
    require(argc == 2, "expected a single project demo path");
    size_t size = 0;
    uint8_t *bytes = read_demo(argv[1], &size);
    require(size > 10, "cannot read complete demo");
    const bool is_lnx = size >= 4 && memcmp(bytes, "LYNX", 4) == 0;

    retro_set_environment(environment);
    retro_set_video_refresh(video);
    retro_set_audio_sample_batch(audio);
    retro_set_input_poll(poll_input);
    retro_set_input_state(input);
    retro_init();
    require(retro_api_version() == RETRO_API_VERSION, "unexpected API version");

    struct retro_system_info info;
    retro_get_system_info(&info);
    require(strcmp(info.valid_extensions, "bll|lnx") == 0 && !info.need_fullpath,
            "unexpected content contract");

    struct retro_game_info game = {.path = argv[1], .data = bytes, .size = size};
    require(retro_load_game(&game), "core rejected the project demo");
    struct retro_game_info invalid = {.data = "LYNX", .size = 4};
    require(!retro_load_game(&invalid), "core accepted the invalid content");
    memset(bytes, 0, size); /* The frontend can release its source buffer. */
    free(bytes);
    bytes = NULL;

    struct retro_system_av_info av;
    retro_get_system_av_info(&av);
    require(av.timing.fps == 60 && av.timing.sample_rate == 40000, "unexpected frontend cadence");

    if (is_lnx) {
        /* One save/restore round trip through the shipped adapter, backed by
           the existing snapshot. The buffer is host-owned; the adapter opens
           no file. */
        const size_t snapshot_size = retro_serialize_size();
        require(snapshot_size > 0, "the loaded .lnx reports no snapshot size");
        uint8_t *snapshot = malloc(snapshot_size);
        require(snapshot != NULL, "cannot allocate the smoke snapshot");
        require(retro_serialize(snapshot, snapshot_size), "cannot save the smoke snapshot");
        require(retro_unserialize(snapshot, snapshot_size), "cannot restore the smoke snapshot");
        free(snapshot);
        run_frames(30);
        require(video_calls == 30, "incorrect callback counts");
        require(!guest_stopped_logged, "lnx guest stopped before the next frontend frame");
        retro_unload_game();
        retro_deinit();
        puts("libretro smoke: lnx load and video passed");
        return EXIT_SUCCESS;
    }

    run_frames(30);
    uint32_t released_hash = video_hash;
    require(!audible, "demo should be silent before input");
    press_a = true;
    run_frames(30);
    require(video_calls == 60 && input_polls == 60, "incorrect callback counts");
    require(audio_frames >= 39999 && audio_frames <= 40000 && audible,
            "incorrect audio cadence or missing input response");
    require(video_hash != released_hash, "input did not change rendered output");

    retro_set_controller_port_device(0, RETRO_DEVICE_NONE);
    run_frames(5);
    require(video_hash == released_hash, "disabled controller still sends input");
    retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    press_a = false;
    retro_reset();
    audible = false;
    run_frames(30);
    require(video_hash == released_hash && !audible, "reset did not restore boot behavior");
    retro_unload_game();
    retro_deinit();
    puts("libretro smoke: demo load, video, audio, input, refusal and reset passed");
    return EXIT_SUCCESS;
}
