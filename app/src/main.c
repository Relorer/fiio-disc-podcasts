#include "app.h"
#include "key_input.h"
#include "radio_ui.h"
#include "screen_control.h"
#include "status_bar.h"
#include "ui.h"
#include "disc_hw.h"
#include "lvgl/lvgl.h"
#include "fbdev.h"
#include "evdev.h"

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <glob.h>
#include <limits.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define SCREEN_SIZE 360
#define TOUCH_NAME "cst816t"

static lv_color_t pixels[SCREEN_SIZE * SCREEN_SIZE];

static void request_exit(int signal_number)
{
    (void)signal_number;
    app_request_exit();
}

static bool open_touch(const char *path)
{
    if (path)
        return evdev_set_file(path);

    glob_t devices = {0};
    bool opened = false;
    if (glob("/dev/input/event*", 0, NULL, &devices) == 0) {
        for (size_t i = 0; i < devices.gl_pathc; ++i) {
            char name[64] = {0};
            int fd = open(devices.gl_pathv[i], O_RDONLY | O_CLOEXEC);
            if (fd < 0)
                continue;
            int result = ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
            close(fd);
            if (result > 0 && strcmp(name, TOUCH_NAME) == 0) {
                opened = evdev_set_file(devices.gl_pathv[i]);
                break;
            }
        }
    }
    globfree(&devices);
    return opened;
}

static uint32_t monotonic_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint32_t)((uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

// Keep frame timings in RAM. Writing logs during a transition would skew them.
typedef struct {
    const char *from, *to;
    uint32_t elapsed;
} frame_sample;

static frame_sample frames[64];
static unsigned frame_count;
static uint32_t touch_time;
static bool touch_down;

static void read_touch(lv_indev_drv_t *driver, lv_indev_data_t *data)
{
    data->continue_reading = evdev_read(driver, data);
    bool pressed = data->state == LV_INDEV_STATE_PRESSED;
    if (pressed || touch_down)
        touch_time = monotonic_ms();
    touch_down = pressed;
    ui_handle_touch(driver, data);
}

static void frame_ready(lv_disp_drv_t *display, uint32_t elapsed, uint32_t pixels_drawn)
{
    (void)display;
    (void)elapsed;
    (void)pixels_drawn;
    static const char *previous;
    const char *screen = ui_screen_name();
    if (previous && screen != previous && touch_time)
        frames[frame_count++ % 64] = (frame_sample){previous, screen, monotonic_ms() - touch_time};
    previous = screen;
}

static void write_timings(void)
{
    if (!frame_count)
        return;
    FILE *file = fopen(APP_DATA_ROOT "/navigation.csv", "w");
    if (!file)
        return;
    fprintf(file, "from,to,input_to_frame_ms\n");
    for (unsigned i = frame_count > 64 ? frame_count - 64 : 0; i < frame_count; ++i) {
        frame_sample *sample = &frames[i % 64];
        fprintf(file, "%s,%s,%u\n", sample->from, sample->to, (unsigned)sample->elapsed);
    }
    fclose(file);
}

static int run_ui(const char *touch_path)
{
    int result = -1;
    struct fb_var_screeninfo original;
    int framebuffer = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (framebuffer < 0) {
        perror("open /dev/fb0");
        return -1;
    }
    if (ioctl(framebuffer, FBIOGET_VSCREENINFO, &original) < 0) {
        perror("FBIOGET_VSCREENINFO");
        close(framebuffer);
        return -1;
    }
    if (original.xres != SCREEN_SIZE || original.yres != SCREEN_SIZE ||
        original.bits_per_pixel != 32 || original.yres_virtual < 2 * SCREEN_SIZE) {
        fprintf(stderr, "Expected a 360x360 32-bit framebuffer with two pages\n");
        close(framebuffer);
        return -1;
    }
    if (!open_touch(touch_path)) {
        fprintf(stderr, "Cannot open touch device: %s\n", touch_path ? touch_path : TOUCH_NAME);
        close(framebuffer);
        return -1;
    }

    lv_init();
    fbdev_init();
    if (!fbdev_is_ready()) {
        fprintf(stderr, "Framebuffer page flipping is unavailable\n");
        goto cleanup;
    }

    lv_disp_draw_buf_t buffer;
    lv_disp_draw_buf_init(&buffer, pixels, NULL, SCREEN_SIZE * SCREEN_SIZE);
    lv_disp_drv_t display;
    lv_disp_drv_init(&display);
    display.draw_buf = &buffer;
    display.flush_cb = fbdev_flush;
    display.monitor_cb = frame_ready;
    display.hor_res = SCREEN_SIZE;
    display.ver_res = SCREEN_SIZE;
    display.rotated = LV_DISP_ROT_180;
    display.sw_rotate = 1;
    lv_disp_t *lcd = lv_disp_drv_register(&display);
    if (!lcd)
        goto cleanup;

    lv_indev_drv_t touch;
    lv_indev_drv_init(&touch);
    touch.type = LV_INDEV_TYPE_POINTER;
    touch.read_cb = read_touch;
    if (!lv_indev_drv_register(&touch))
        goto cleanup;

    ui_configure_pointer(lcd, &touch);
    ui_create();
    lv_refr_now(NULL);
    key_input_open();
    screen_control_init();

    uint32_t previous = monotonic_ms();
    while (!app_exiting() && fbdev_is_ready()) {
        uint32_t now = monotonic_ms();
        uint32_t elapsed = now - previous;
        previous = now;
        lv_tick_inc(elapsed);
        key_input_poll();
        status_bar_update();
        radio_ui_poll();
        ui_poll(elapsed);
        /* Keep LVGL idle while the panel is off; downloads continue. */
        uint32_t delay = 5;
        if (!screen_control_is_off()) {
            uint32_t next = lv_timer_handler();
            delay = LV_MIN(delay, next);
        }
        // fbdev_flush already waits for vsync. Include that time in the budget.
        uint32_t spent = monotonic_ms() - now;
        if (spent < delay)
            usleep((delay - spent) * 1000);
    }
    result = fbdev_is_ready() ? 0 : -1;

cleanup:
    screen_control_wake();
    radio_ui_close();
    key_input_close();
    ui_destroy();
    write_timings();
    evdev_close();
    fbdev_exit();
    if (ioctl(framebuffer, FBIOPAN_DISPLAY, &original) < 0) {
        perror("restore framebuffer page");
        result = -1;
    }
    close(framebuffer);
    return result;
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"touch", required_argument, NULL, 't'},
        {"help", no_argument, NULL, 'h'},
        {0}
    };
    const char *touch_path = NULL;
    int option;
    while ((option = getopt_long(argc, argv, "", options, NULL)) != -1) {
        switch (option) {
        case 't':
            touch_path = optarg;
            break;
        case 'h':
            puts("Usage: fiio-disc-podcasts [--touch /dev/input/eventN] [--help]");
            return EXIT_SUCCESS;
        default:
            goto invalid;
        }
    }
    if (optind != argc)
        goto invalid;

    struct sigaction action = {.sa_handler = request_exit};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) < 0 || sigaction(SIGTERM, &action, NULL) < 0) {
        perror("sigaction");
        return EXIT_FAILURE;
    }


    return run_ui(touch_path) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;

invalid:
    fputs("Usage: fiio-disc-podcasts [--touch /dev/input/eventN] [--help]\n", stderr);
    return 2;
}
