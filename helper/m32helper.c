// m32helper: turns the Komplete Kontrol M32's buttons and 4-D encoder (USB HID) into MIDI on an
// ALSA sequencer port called "M32 Controls", which the MPC can read with a controller script.
//
// It runs as its own process, so a fault here cannot take the MPC software down. One copy runs at a
// time; it keeps running while the MPC is on and waits for the keyboard when it is unplugged.
//
// MIDI it sends on channel 1:
//   note N on/off   flag bit N of HID input report 0x01 changed (buttons, encoder moves and push,
//                   knob touch, pedal). Bits are numbered from bit 0 of report byte 1.
//   CC 20           4-D encoder turned: 1-63 = that many counts one way, 65-127 = the other way.
//
// MIDI it accepts on the same port:
//   CC N, value V   set the backlight of button N (0-20): 0 = off, 4 = dim, 7 = bright. It is sent
//                   to the keyboard as HID output report 0x80 in its one-light form (AA AB AC N V),
//                   so lights the keyboard runs itself (octave, page) are left alone. The last value
//                   of each light is sent again when the keyboard is plugged back in.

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

static snd_seq_t *seq;
static int port = -1;
static int led_value[LED_COUNT];   /* -1 = never set by the script */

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

// Apply light commands waiting on the sequencer port. With no keyboard (fd < 0) only remember them.
static void read_seq(int fd) {
    snd_seq_event_t *ev;
    while (snd_seq_event_input(seq, &ev) >= 0 && ev) {
        if (ev->type != SND_SEQ_EVENT_CONTROLLER) continue;
        int led = (int)ev->data.control.param, value = ev->data.control.value;
        if (led < 0 || led >= LED_COUNT || value < 0 || value > 127) continue;
        led_value[led] = value;
        if (fd >= 0) write_led(fd, led, value);
    }
}

// Send a note for every flag that differs between two states.
static void send_changes(const unsigned char *was, const unsigned char *now) {
    for (int bit = 0; bit < FLAG_BITS; bit++) {
        int a = (was[bit / 8] >> (bit % 8)) & 1, b = (now[bit / 8] >> (bit % 8)) & 1;
        if (a != b) send_note(bit, b);
    }
}

// The keyboard reports only when something changes, so its first report already holds a press and
// counts like any other: flags starts at all off. Only the encoder needs a starting position.
// Returns 1 for a new report handled, 0 for a report ignored, -1 when the keyboard has gone.
static int read_hid(int fd, unsigned char *flags, int *encoder, int *have_encoder) {
    unsigned char buf[64];
    ssize_t r = read(fd, buf, sizeof buf);
    if (r < 0) {
        if (errno == EINTR || errno == EAGAIN) return 0;
        logf_("read ended: %s", strerror(errno));
        return -1;
    }
    if (r <= ENCODER_BYTE || buf[0] != REPORT_ID) return 0;

    int enc = buf[ENCODER_BYTE] & 0x0F;
    if (!*have_encoder) {
        *encoder = enc;
        *have_encoder = 1;
        logf_("first report: flags %02x %02x %02x %02x %02x, encoder %d",
              buf[1], buf[2], buf[3], buf[4], buf[5], enc);
    }

    send_changes(flags, buf + 1);
    memcpy(flags, buf + 1, FLAG_BYTES);

    int delta = (enc - *encoder) & 0x0F;
    if (delta >= 8) delta -= 16;
    *encoder = enc;
    if (delta != 0) send_cc(ENCODER_CC, delta > 0 ? delta : 128 + delta);
    return 1;
}

// Wait for the keyboard's reports and for light commands. Returns when the keyboard goes away, or
// after one second when there is no keyboard (fd < 0), so the caller can look for it again.
// flags is left holding the buttons that were down when the keyboard went.
static void run(int fd, unsigned char *flags) {
    int have_encoder = 0, encoder = 0;

    if (fd >= 0)
        for (int led = 0; led < LED_COUNT; led++)
            if (led_value[led] >= 0) write_led(fd, led, led_value[led]);

    int nseq = snd_seq_poll_descriptors_count(seq, POLLIN);
    if (nseq < 0 || nseq > 7) nseq = 0;
    for (;;) {
        struct pollfd pfd[8];
        int n = 0;
        if (fd >= 0) pfd[n++] = (struct pollfd){.fd = fd, .events = POLLIN};
        int seq_first = n;
        n += snd_seq_poll_descriptors(seq, pfd + n, (unsigned)nseq, POLLIN);

        int ready = poll(pfd, (nfds_t)n, fd >= 0 ? -1 : 1000);
        if (ready < 0 && errno != EINTR) return;
        if (ready == 0) return;  // no keyboard: time to look for it again

        for (int i = seq_first; i < n; i++)
            if (pfd[i].revents & POLLIN) { read_seq(fd); break; }
        if (fd >= 0 && (pfd[0].revents & (POLLERR | POLLHUP | POLLNVAL))) {
            logf_("keyboard gone");
            return;
        }
        if (fd >= 0 && (pfd[0].revents & POLLIN) && read_hid(fd, flags, &encoder, &have_encoder) < 0)
            return;
    }
}

// Serve one connected keyboard until it goes away, then release every button that was still down.
static void use_keyboard(int fd) {
    static const unsigned char all_off[FLAG_BYTES];
    unsigned char flags[FLAG_BYTES] = {0};
    run(fd, flags);
    send_changes(flags, all_off);
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--detach") == 0) detach();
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
            run(-1, NULL);  // keep taking light commands while waiting for the keyboard
            continue;
        }
        logf_("reading %s", path);
        use_keyboard(fd);
        close(fd);
    }
}
