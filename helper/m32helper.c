// m32helper: turns the Komplete Kontrol M32's buttons, 4-D encoder and knobs (USB HID) into MIDI on
// an ALSA sequencer port called "M32 Controls", which the MPC can read with a controller script. It
// also draws text from the script on the M32's screen.
//
// It runs as its own process, so a fault here cannot take the MPC software down. One copy runs at a
// time; it keeps running while the MPC is on and waits for the keyboard when it is unplugged.
//
// MIDI it sends on channel 1:
//   note N on/off   flag bit N of HID input report 0x01 changed (buttons, encoder moves and push,
//                   knob touch, pedal). Bits are numbered from bit 0 of report byte 1.
//   CC 20           4-D encoder turned: 1-63 = that many counts one way, 65-127 = the other way.
//   CC 21-28        knobs 1-8 turned, in the same form, while the helper has the screen and knobs.
//   CC 29           127 = the helper has the screen and knobs, 0 = the keyboard runs them itself.
//
// MIDI it accepts on the same port:
//   CC N, value V   set the backlight of button N (0-20): 0 = off, 4 = dim, 7 = bright. It is sent
//                   to the keyboard as HID output report 0x80 in its one-light form (AA AB AC N V),
//                   so other lights are left alone. The last value of each light is sent again
//                   when the keyboard is plugged back in. The helper sets the octave lights itself.
//   F0 7D 4D 33 32 01 F7               take over the screen and knobs, now and after each replug
//   F0 7D 4D 33 32 02 F7               give them back to the keyboard
//   F0 7D 4D 33 32 04 minutes F7       run the screen saver after that many minutes without use, or
//                                      never for 127
//   F0 7D 4D 33 32 03 bar text F7      show text: a title, a line feed and a value. bar is 1-101
//                                      for a level of 0-100 %, or 127 for none.
//
// With the screen and knobs taken over, the knobs have no end stops and send nothing on the
// keyboard's own MIDI port. Keys, strips and pedal are not affected. The keyboard forgets all this
// when it is unplugged, and the helper gives both back when it is stopped.

#define _GNU_SOURCE
#include <alsa/asoundlib.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "m32saver.h"
#include "m32screen.h"

#define PORT_NAME "M32 Controls"
#define HID_ID "HID_ID=0003:000017CC:00001860"
#define REPORT_ID 0x01
#define FLAG_BYTES 5
#define FLAG_BITS (FLAG_BYTES * 8)
#define ENCODER_BYTE 24
#define ENCODER_CC 20
#define LOG_PATH "/tmp/m32helper.log"
#define LED_REPORT_ID 0x80
#define LED_REPORT_SIZE 22   /* report id + 21 bytes */
#define LED_COUNT 21
#define ROUTING_REPORT_ID 0xA0
#define SCREEN_REPORT_ID 0xE0
#define SCREEN_REPORT_SIZE 265       /* report id, 8 bytes of position and size, half the screen */
#define KNOB_COUNT 8
#define KNOB_BYTE 6                  /* 8 positions of 16 bits */
#define KNOB_RANGE 1000              /* positions wrap here */
#define KNOB_COUNTS_PER_CLICK 8
#define FIRST_KNOB_CC 21
#define TAKEN_CC 29
#define OCTAVE_BYTE 37               /* (octave - 1) * 12 - 7, or 0 at the lowest octave */
#define LOWEST_OCTAVE 1
#define DEFAULT_OCTAVE 5
#define HIGHEST_OCTAVE 10
#define SHIFT_FLAG 0
#define OCTAVE_DOWN 19               /* flag and light */
#define OCTAVE_UP 20
#define LIGHT_OFF 0
#define LIGHT_DIM 4
#define LIGHT_BRIGHT 7

static snd_seq_t *seq;
static int port = -1;
static int led_value[LED_COUNT];   /* -1 = never set by the script */

static int want_takeover;            /* the script asked for the screen and knobs */
static volatile sig_atomic_t taken_fd = -1;   /* the keyboard whose screen and knobs the helper has */
static unsigned char picture[SCREEN_BYTES];
static int picture_changed;

static int saver_after_ms;           /* 0 = no screen saver */
static int saver_running;
static unsigned saver_frame;
static long long last_use_ms, next_frame_ms;

static unsigned char sysex[256];     /* message being received */
static unsigned sysex_length;

static void logf_(const char *fmt, ...) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    fprintf(stderr, "[%6ld.%03ld] ", (long)ts.tv_sec, ts.tv_nsec / 1000000);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

// Detach from the MPC process: new session, no inherited files, default signals and scheduling.
static void detach(void) {
    pid_t pid = fork();
    if (pid < 0) _exit(1);
    if (pid > 0) _exit(0);  // the launcher reaps this first child at once
    setsid();
    close_range(3, ~0U, 0);
    int null = open("/dev/null", O_RDWR);
    int log = open(LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (null >= 0) dup2(null, 0);
    if (log >= 0) { dup2(log, 1); dup2(log, 2); }
    if (null > 2) close(null);
    if (log > 2) close(log);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    for (int s = 1; s < NSIG; s++) signal(s, SIG_DFL);
    signal(SIGPIPE, SIG_IGN);
    struct sched_param sp = {0};
    sched_setscheduler(0, SCHED_OTHER, &sp);
    if (chdir("/") != 0) { /* not fatal */ }
}

// One copy only: hold an abstract socket name for as long as this process lives.
static int claim_single_instance(void) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 0;
    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    const char name[] = "\0m32helper";
    memcpy(addr.sun_path, name, sizeof name - 1);
    if (bind(fd, (struct sockaddr *)&addr, offsetof(struct sockaddr_un, sun_path) + sizeof name - 1) != 0) {
        close(fd);
        return 0;
    }
    return 1;  // fd intentionally kept open
}

static int open_seq(void) {
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) < 0) return 0;
    snd_seq_set_client_name(seq, PORT_NAME);
    port = snd_seq_create_simple_port(seq, PORT_NAME,
                                      SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ |
                                      SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
                                      SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    return port >= 0;
}

static void send_event(snd_seq_event_t *ev) {
    snd_seq_ev_set_source(ev, port);
    snd_seq_ev_set_subs(ev);
    snd_seq_ev_set_direct(ev);
    snd_seq_event_output_direct(seq, ev);
}

static void send_note(int note, int on) {
    snd_seq_event_t ev;
    snd_seq_ev_clear(&ev);
    if (on) snd_seq_ev_set_noteon(&ev, 0, note, 127);
    else snd_seq_ev_set_noteoff(&ev, 0, note, 0);
    send_event(&ev);
}

static void send_cc(int cc, int value) {
    snd_seq_event_t ev;
    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_controller(&ev, 0, cc, value);
    send_event(&ev);
}

// Find the M32's hidraw node by its USB ids. Returns an open fd or -1.
static int open_m32(char *path_out, size_t n) {
    DIR *d = opendir("/sys/class/hidraw");
    if (!d) return -1;
    struct dirent *e;
    int fd = -1;
    while (fd < 0 && (e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, "hidraw", 6) != 0) continue;
        char uevent[300], line[256];
        snprintf(uevent, sizeof uevent, "/sys/class/hidraw/%s/device/uevent", e->d_name);
        FILE *f = fopen(uevent, "r");
        if (!f) continue;
        int match = 0;
        while (fgets(line, sizeof line, f))
            if (strncmp(line, HID_ID, strlen(HID_ID)) == 0) match = 1;
        fclose(f);
        if (!match) continue;
        snprintf(path_out, n, "/dev/%s", e->d_name);
        fd = open(path_out, O_RDWR | O_CLOEXEC);
    }
    closedir(d);
    return fd;
}

static void write_led(int fd, int led, int value) {
    unsigned char report[LED_REPORT_SIZE] = {LED_REPORT_ID, 0xAA, 0xAB, 0xAC, (unsigned char)led,
                                             (unsigned char)value};
    if (write(fd, report, sizeof report) != (ssize_t)sizeof report)
        logf_("light %d: write failed: %s", led, strerror(errno));
}

// Both reports hold in RAM only. The first byte says what the keyboard sends as MIDI (1 = pedal,
// 2 = strips, 4 = knobs), the second what it reports over HID. Knobs on HID also free the screen.
static const unsigned char take_report[] = {ROUTING_REPORT_ID, 0x03, 0x04};
static const unsigned char give_report[] = {ROUTING_REPORT_ID, 0x07, 0x00};

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static void send_frame(const unsigned char *frame) {
    if (taken_fd < 0) return;
    for (int band = 0; band < 4; band += 2) {
        // Left edge, first band, width and number of bands, 16 bits each. A 0 bit is a lit pixel.
        unsigned char report[SCREEN_REPORT_SIZE] = {SCREEN_REPORT_ID, 0, 0, (unsigned char)band, 0,
                                                    SCREEN_WIDTH, 0, 2, 0};
        for (int i = 0; i < SCREEN_BYTES / 2; i++)
            report[9 + i] = (unsigned char)~frame[band * SCREEN_WIDTH + i];
        if (write(taken_fd, report, sizeof report) != (ssize_t)sizeof report) {
            logf_("screen: write failed: %s", strerror(errno));
            return;
        }
    }
}

// Show the script's text, in place of the screen saver if it is running.
static void send_picture(void) {
    if (taken_fd < 0) return;
    last_use_ms = now_ms();
    saver_running = 0;
    picture_changed = 0;
    send_frame(picture);
}

// The keyboard was used: put off the screen saver, or end it.
static void keyboard_used(void) {
    if (saver_running) send_picture();
    last_use_ms = now_ms();
}

// Start the screen saver or draw its next frame when that is due. Returns the milliseconds until
// there is something to do again, or -1 for never.
static int run_saver(void) {
    if (taken_fd < 0 || saver_after_ms == 0) return -1;
    long long now = now_ms();
    if (!saver_running) {
        if (now - last_use_ms < saver_after_ms) return (int)(last_use_ms + saver_after_ms - now);
        saver_running = 1;
        next_frame_ms = now;
    }
    if (now >= next_frame_ms) {
        unsigned char frame[SCREEN_BYTES];
        draw_saver(frame, saver_frame++);
        send_frame(frame);
        next_frame_ms = now + SAVER_FRAME_MS;
    }
    now = now_ms();
    return next_frame_ms > now ? (int)(next_frame_ms - now) : 0;
}

static void take_over(int fd) {
    if (write(fd, take_report, sizeof take_report) != (ssize_t)sizeof take_report) {
        logf_("take over: write failed: %s", strerror(errno));
        return;
    }
    if (taken_fd < 0) logf_("screen and knobs taken over");
    taken_fd = fd;
    send_picture();
    send_cc(TAKEN_CC, 127);
}

static void give_back(void) {
    if (taken_fd < 0) return;
    if (write(taken_fd, give_report, sizeof give_report) == (ssize_t)sizeof give_report)
        logf_("screen and knobs given back");
    taken_fd = -1;
    send_cc(TAKEN_CC, 0);
}

static void on_stop(int s) {
    (void)s;
    if (taken_fd >= 0 && write(taken_fd, give_report, sizeof give_report) < 0) { /* nothing to do */ }
    _exit(0);
}

// A complete message from the script, F0 to F7.
static void handle_sysex(int fd) {
    static const unsigned char id[] = {0xF0, 0x7D, 0x4D, 0x33, 0x32};
    if (sysex_length < sizeof id + 2 || memcmp(sysex, id, sizeof id) != 0) return;
    int command = sysex[sizeof id];
    if (command == 1) {
        want_takeover = 1;
        if (fd >= 0) take_over(fd);
    } else if (command == 2) {
        want_takeover = 0;
        give_back();
    } else if (command == 3 && sysex_length > sizeof id + 2) {
        int bar = sysex[sizeof id + 1];
        char *title = (char *)sysex + sizeof id + 2, *value;
        sysex[sysex_length - 1] = 0;   // the closing F7
        value = strchr(title, '\n');
        if (value) *value++ = 0;
        draw_screen(picture, title, value ? value : "", bar >= 1 && bar <= 101 ? bar - 1 : NO_BAR);
        picture_changed = 1;
    } else if (command == 4 && sysex_length > sizeof id + 2) {
        int minutes = sysex[sizeof id + 1];
        saver_after_ms = minutes >= 1 && minutes < 127 ? minutes * 60000 : 0;
        if (saver_running) send_picture();
    }
}

// Long messages can arrive in several events. One that does not fit is dropped.
static void read_sysex(int fd, const unsigned char *data, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        if (data[i] == 0xF0) sysex_length = 0;
        if (sysex_length < sizeof sysex) sysex[sysex_length] = data[i];
        sysex_length++;
        if (data[i] == 0xF7) {
            if (sysex_length <= sizeof sysex) handle_sysex(fd);
            sysex_length = 0;
        }
    }
}

// Apply the script's messages waiting on the sequencer port. With no keyboard (fd < 0) only
// remember them. Of several texts waiting, only the last is drawn.
static void read_seq(int fd) {
    snd_seq_event_t *ev;
    while (snd_seq_event_input(seq, &ev) >= 0 && ev) {
        if (ev->type == SND_SEQ_EVENT_SYSEX) read_sysex(fd, ev->data.ext.ptr, ev->data.ext.len);
        if (ev->type != SND_SEQ_EVENT_CONTROLLER) continue;
        int led = (int)ev->data.control.param, value = ev->data.control.value;
        if (led < 0 || led >= LED_COUNT || value < 0 || value > 127) continue;
        led_value[led] = value;
        if (fd >= 0) write_led(fd, led, value);
    }
    if (picture_changed) send_picture();
}

// Send a note for every flag that differs between two states.
static void send_changes(const unsigned char *was, const unsigned char *now) {
    for (int bit = 0; bit < FLAG_BITS; bit++) {
        int a = (was[bit / 8] >> (bit % 8)) & 1, b = (now[bit / 8] >> (bit % 8)) & 1;
        if (a != b) send_note(bit, b);
    }
}

// Signed clicks between two knob positions, which wrap.
static int knob_clicks(int was, int now) {
    int delta = now - was;
    if (delta > KNOB_RANGE / 2) delta -= KNOB_RANGE;
    if (delta < -KNOB_RANGE / 2) delta += KNOB_RANGE;
    int half = delta < 0 ? -KNOB_COUNTS_PER_CLICK / 2 : KNOB_COUNTS_PER_CLICK / 2;
    return (delta + half) / KNOB_COUNTS_PER_CLICK;
}

static int flag_is_set(const unsigned char *report, int flag) {
    return report[1 + flag / 8] >> (flag % 8) & 1;
}

// The keyboard lights Octave - below the default octave and Octave + above it. Do the same, but
// turn a light off where its button can go no further. The keyboard sets both lights when the
// octave changes, and Octave - shows fixed velocity while Shift is held, so set them again after
// each. shown holds what the lights were last set for, or -1.
static void set_octave_lights(int fd, const unsigned char *report, int *shown) {
    if (flag_is_set(report, SHIFT_FLAG)) {
        *shown = -1;
        return;
    }
    int octave = ((signed char)report[OCTAVE_BYTE] + 7) / 12 + 1;
    int state = octave * 4 + flag_is_set(report, OCTAVE_DOWN) * 2 + flag_is_set(report, OCTAVE_UP);
    if (state == *shown) return;
    *shown = state;
    write_led(fd, OCTAVE_DOWN, octave <= LOWEST_OCTAVE ? LIGHT_OFF : octave < DEFAULT_OCTAVE ? LIGHT_BRIGHT : LIGHT_DIM);
    write_led(fd, OCTAVE_UP, octave >= HIGHEST_OCTAVE ? LIGHT_OFF : octave > DEFAULT_OCTAVE ? LIGHT_BRIGHT : LIGHT_DIM);
}

// The keyboard reports only when something changes, so its first report already holds a press and
// counts like any other: flags starts at all off. Only the encoder and knobs need a starting
// position. Returns 1 for a new report handled, 0 for a report ignored, -1 when the keyboard has
// gone.
static int read_hid(int fd, unsigned char *flags, int *encoder, int *knobs, int *have_start,
                    int *octave_shown) {
    unsigned char buf[64];
    ssize_t r = read(fd, buf, sizeof buf);
    if (r < 0) {
        if (errno == EINTR || errno == EAGAIN) return 0;
        logf_("read ended: %s", strerror(errno));
        return -1;
    }
    if (r <= ENCODER_BYTE || buf[0] != REPORT_ID) return 0;

    keyboard_used();

    int enc = buf[ENCODER_BYTE] & 0x0F, position[KNOB_COUNT];
    for (int k = 0; k < KNOB_COUNT; k++)
        position[k] = buf[KNOB_BYTE + 2 * k] | buf[KNOB_BYTE + 2 * k + 1] << 8;
    if (!*have_start) {
        *encoder = enc;
        memcpy(knobs, position, sizeof position);
        *have_start = 1;
        logf_("first report: flags %02x %02x %02x %02x %02x, encoder %d",
              buf[1], buf[2], buf[3], buf[4], buf[5], enc);
    }

    send_changes(flags, buf + 1);
    memcpy(flags, buf + 1, FLAG_BYTES);
    if (r > OCTAVE_BYTE) set_octave_lights(fd, buf, octave_shown);

    int delta = (enc - *encoder) & 0x0F;
    if (delta >= 8) delta -= 16;
    *encoder = enc;
    if (delta != 0) send_cc(ENCODER_CC, delta > 0 ? delta : 128 + delta);

    for (int k = 0; k < KNOB_COUNT; k++) {
        int clicks = knob_clicks(knobs[k], position[k]);
        knobs[k] = position[k];
        if (clicks != 0 && taken_fd >= 0) send_cc(FIRST_KNOB_CC + k, clicks > 0 ? clicks : 128 + clicks);
    }
    return 1;
}

// Wait for the keyboard's reports and for the script's messages. Returns when the keyboard goes away, or
// after one second when there is no keyboard (fd < 0), so the caller can look for it again.
// flags is left holding the buttons that were down when the keyboard went.
static void run(int fd, unsigned char *flags) {
    int have_start = 0, encoder = 0, octave_shown = -1, knobs[KNOB_COUNT] = {0};

    if (fd >= 0) {
        for (int led = 0; led < LED_COUNT; led++)
            if (led_value[led] >= 0) write_led(fd, led, led_value[led]);
        if (want_takeover) take_over(fd);
    }

    int nseq = snd_seq_poll_descriptors_count(seq, POLLIN);
    if (nseq < 0 || nseq > 7) nseq = 0;
    for (;;) {
        struct pollfd pfd[8];
        int n = 0;
        if (fd >= 0) pfd[n++] = (struct pollfd){.fd = fd, .events = POLLIN};
        int seq_first = n;
        n += snd_seq_poll_descriptors(seq, pfd + n, (unsigned)nseq, POLLIN);

        int ready = poll(pfd, (nfds_t)n, fd >= 0 ? run_saver() : 1000);
        if (ready < 0 && errno != EINTR) return;
        if (ready == 0 && fd < 0) return;  // time to look for the keyboard again
        if (ready <= 0) continue;

        for (int i = seq_first; i < n; i++)
            if (pfd[i].revents & POLLIN) { read_seq(fd); break; }
        if (fd >= 0 && (pfd[0].revents & (POLLERR | POLLHUP | POLLNVAL))) {
            logf_("keyboard gone");
            return;
        }
        if (fd >= 0 && (pfd[0].revents & POLLIN) && read_hid(fd, flags, &encoder, knobs, &have_start,
                                                                   &octave_shown) < 0)
            return;
    }
}

// Serve one connected keyboard until it goes away, then release every button that was still down.
static void use_keyboard(int fd) {
    static const unsigned char all_off[FLAG_BYTES];
    unsigned char flags[FLAG_BYTES] = {0};
    run(fd, flags);
    send_changes(flags, all_off);
    if (taken_fd >= 0) {
        taken_fd = -1;
        send_cc(TAKEN_CC, 0);
    }
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--detach") == 0) detach();
    signal(SIGTERM, on_stop);
    signal(SIGINT, on_stop);
    if (!claim_single_instance()) {
        logf_("already running");
        return 0;
    }
    if (!open_seq()) {
        logf_("could not open the ALSA sequencer");
        return 1;
    }
    logf_("sequencer port \"%s\" open", PORT_NAME);

    for (int led = 0; led < LED_COUNT; led++) led_value[led] = -1;

    for (;;) {
        char path[300];
        int fd = open_m32(path, sizeof path);
        if (fd < 0) {
            run(-1, NULL);  // keep taking messages while waiting for the keyboard
            continue;
        }
        logf_("reading %s", path);
        use_keyboard(fd);
        close(fd);
    }
}
