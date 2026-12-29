// Tests m32helper.c on a PC: a socket pair stands in for the keyboard, and the ALSA calls are
// replaced here so the MIDI it sends can be read back. Run helper/test.sh.
#define _GNU_SOURCE
#define M32USB_H                     // instead of m32usb.h, which test_usb.py tests
#include <poll.h>
#include <sys/types.h>
#include <unistd.h>
#define KEYBOARD_READY POLLIN
static int keyboard_open(char *path, size_t n) { (void)path; (void)n; return -1; }
static void keyboard_close(int fd) { close(fd); }
static ssize_t keyboard_read(int fd, unsigned char *data, size_t size) { return read(fd, data, size); }
static ssize_t keyboard_write(int fd, const void *data, size_t size) { return write(fd, data, size); }

#define main m32helper_main
#include "m32helper.c"
#undef main
#include <sys/wait.h>

static char sent[4000];

int snd_seq_event_output_direct(snd_seq_t *h, snd_seq_event_t *ev) {
    (void)h;
    char one[32];
    if (ev->type == SND_SEQ_EVENT_CONTROLLER)
        snprintf(one, sizeof one, "cc%u=%d ", ev->data.control.param, ev->data.control.value);
    else
        snprintf(one, sizeof one, "%s%d ", ev->type == SND_SEQ_EVENT_NOTEON ? "+" : "-", ev->data.note.note);
    strcat(sent, one);
    return 0;
}
int snd_seq_poll_descriptors_count(snd_seq_t *h, short e) { (void)h; (void)e; return 0; }
int snd_seq_poll_descriptors(snd_seq_t *h, struct pollfd *p, unsigned n, short e) { (void)h; (void)p; (void)n; (void)e; return 0; }

typedef struct { int button, encoder; } Report;   // button < 0 = none down

// Send the reports, unplug, and compare the MIDI the helper sent.
static int check(const char *name, const Report *r, int n, const char *want) {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) return 1;
    for (int i = 0; i < LED_COUNT; i++) led_value[i] = -1;
    for (int i = 0; i < n; i++) {
        unsigned char buf[32] = {REPORT_ID};
        if (r[i].button >= 0) buf[1 + r[i].button / 8] = (unsigned char)(1 << (r[i].button % 8));
        buf[ENCODER_BYTE] = (unsigned char)r[i].encoder;
        if (write(sv[1], buf, sizeof buf) != (ssize_t)sizeof buf) return 1;
    }
    sent[0] = 0;
    pid_t unplug = fork();   // unplug after the reports have been read
    if (unplug == 0) { close(sv[0]); usleep(150000); shutdown(sv[1], SHUT_RDWR); _exit(0); }
    use_keyboard(sv[0]);
    close(sv[0]);
    close(sv[1]);
    int bad = strcmp(sent, want) != 0;
    printf("%s  %s: sent \"%s\"%s%s%s\n", bad ? "FAIL" : "ok  ", name, sent, bad ? ", want \"" : "", bad ? want : "", bad ? "\"" : "");
    return bad;
}

// Messages waiting for the helper, as the sequencer would deliver them.
static snd_seq_event_t waiting[8];
static int waiting_n, waiting_i;
int snd_seq_event_input(snd_seq_t *h, snd_seq_event_t **ev) {
    (void)h;
    if (waiting_i >= waiting_n) { waiting_i = waiting_n = 0; return -EAGAIN; }
    *ev = &waiting[waiting_i++];
    return 0;
}

static void queue_sysex(const char *bytes, unsigned n) {
    snd_seq_event_t *ev = &waiting[waiting_n++];
    snd_seq_ev_clear(ev);
    snd_seq_ev_set_sysex(ev, n, (void *)(size_t)bytes);
}
#define SYSEX(text) queue_sysex("\xF0\x7D" "M32" text "\xF7", sizeof("\xF0\x7D" "M32" text "\xF7") - 1)

static int expect(const char *name, int ok) {
    printf("%s  %s%s%s%s\n", ok ? "ok  " : "FAIL", name, ok ? "" : ": sent \"", ok ? "" : sent, ok ? "" : "\"");
    return !ok;
}

// What the keyboard received: reads one report and compares its first bytes.
static int got(int fd, const void *want, size_t n, size_t size) {
    unsigned char buf[300];
    return recv(fd, buf, sizeof buf, MSG_DONTWAIT) == (ssize_t)size && memcmp(buf, want, n) == 0;
}
static int got_picture(int fd) {
    unsigned char seen[SCREEN_BYTES], buf[300];
    for (int band = 0; band < 4; band += 2) {
        const unsigned char head[] = {0xE0, 0, 0, (unsigned char)band, 0, 0x80, 0, 0x02, 0};
        if (recv(fd, buf, sizeof buf, MSG_DONTWAIT) != SCREEN_REPORT_SIZE || memcmp(buf, head, sizeof head) != 0) return 0;
        for (int i = 0; i < 256; i++) seen[band * 128 + i] = (unsigned char)~buf[9 + i];
    }
    return memcmp(seen, picture, sizeof seen) == 0;
}
static int nothing_left(int fd) { char c; return recv(fd, &c, 1, MSG_DONTWAIT) < 0; }

static void send_knobs(int fd, const int *position) {
    unsigned char buf[37] = {REPORT_ID};   // without the octave
    for (int k = 0; k < KNOB_COUNT; k++) {
        buf[KNOB_BYTE + 2 * k] = (unsigned char)position[k];
        buf[KNOB_BYTE + 2 * k + 1] = (unsigned char)(position[k] >> 8);
    }
    if (write(fd, buf, sizeof buf) < 0) printf("write failed\n");
}

static int check_screen_and_knobs(void) {
    const unsigned char take[] = {0xA0, 0x03, 0x04}, give[] = {0xA0, 0x07, 0x00};
    unsigned char flags[FLAG_BYTES] = {0};
    int sv[2], bad = 0, encoder = 0, knobs[KNOB_COUNT] = {0}, start = 0, shown = -1, position[KNOB_COUNT] = {0};
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) return 1;
#define TURN(k, value) (sent[0] = 0, position[(k) - 1] = (value), send_knobs(sv[1], position), \
                        read_hid(sv[0], flags, &encoder, knobs, &start, &shown))

    TURN(3, 984);
    TURN(3, 992);
    bad += expect("knobs stay silent until taken over", sent[0] == 0);

    sent[0] = 0;
    SYSEX("\x03\x33" "Cutoff\n40%");
    read_seq(sv[0]);
    bad += expect("text before the takeover waits", nothing_left(sv[1]));
    SYSEX("\x01");
    read_seq(sv[0]);
    bad += expect("takeover, then the waiting text", got(sv[1], take, 3, 3) && got_picture(sv[1]) &&
                  nothing_left(sv[1]) && strcmp(sent, "cc29=127 ") == 0);

    TURN(3, 0);
    bad += expect("knob wraps upward", strcmp(sent, "cc23=1 ") == 0);
    TURN(3, 976);
    bad += expect("knob wraps downward", strcmp(sent, "cc23=125 ") == 0);
    TURN(3, 1);
    bad += expect("wrap one count short still counts right", strcmp(sent, "cc23=3 ") == 0);
    TURN(8, 80);
    bad += expect("knob 8, ten clicks at once", strcmp(sent, "cc28=10 ") == 0);

    SYSEX("\x03\x01" "One\n1");
    SYSEX("\x03\x65" "Two\n2");
    read_seq(sv[0]);
    bad += expect("only the last of two texts is drawn", got_picture(sv[1]) && nothing_left(sv[1]));

    unsigned char whole[SCREEN_BYTES];
    memcpy(whole, picture, sizeof whole);
    memset(picture, 0, sizeof picture);
    queue_sysex("\xF0\x7DM32\x03\x65Tw", 9);
    queue_sysex("o\n2\xF7", 4);
    read_seq(sv[0]);
    bad += expect("a text split over two events", got_picture(sv[1]) && memcmp(whole, picture, sizeof whole) == 0);

    char big[400];
    memset(big, 'x', sizeof big);
    memcpy(big, "\xF0\x7DM32\x03\x7F", 7);
    big[399] = (char)0xF7;
    queue_sysex(big, sizeof big);
    queue_sysex("\xF0\x7E\x7F\x06\x01\xF7", 6);
    SYSEX("\x03");
    read_seq(sv[0]);
    bad += expect("too long, foreign and empty messages are ignored", nothing_left(sv[1]));

    sent[0] = 0;
    SYSEX("\x02");
    read_seq(sv[0]);
    bad += expect("given back", got(sv[1], give, 3, 3) && nothing_left(sv[1]) && strcmp(sent, "cc29=0 ") == 0);

    SYSEX("\x01");
    read_seq(-1);
    sent[0] = 0;
    pid_t unplug = fork();
    if (unplug == 0) { close(sv[0]); usleep(150000); shutdown(sv[1], SHUT_RDWR); _exit(0); }
    for (int i = 0; i < LED_COUNT; i++) led_value[i] = -1;
    use_keyboard(sv[0]);
    bad += expect("taken over again after a replug", got(sv[1], take, 3, 3) && got_picture(sv[1]) &&
                  strcmp(sent, "cc29=127 cc29=0 ") == 0 && taken_fd == -1);

    close(sv[0]);
    close(sv[1]);

    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) return 1;
    pid_t child = fork();
    if (child == 0) { signal(SIGTERM, on_stop); taken_fd = sv[0]; raise(SIGTERM); _exit(1); }
    int status = 1;
    waitpid(child, &status, 0);
    bad += expect("given back when stopped", status == 0 && got(sv[1], give, 3, 3));
    close(sv[0]);
    close(sv[1]);
    return bad;
}

// A connected keyboard left alone, then used: text, screen saver frames, and the text again.
static int check_screen_saver(void) {
    int sv[2], bad = 0;
    unsigned char seen[SCREEN_BYTES], buf[300];
    const unsigned char take[] = {0xA0, 0x03, 0x04};
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) return 1;
    for (int i = 0; i < LED_COUNT; i++) led_value[i] = -1;
    sent[0] = 0;
    SYSEX("\x03\x7F" "Bass\n128 bpm");
    SYSEX("\x04\x03");
    want_takeover = 1;
    read_seq(-1);
    bad += expect("saver set to 3 minutes", saver_after_ms == 180000);
    SYSEX("\x04\x7F");
    read_seq(-1);
    bad += expect("saver off", saver_after_ms == 0);

    saver_after_ms = 200;
    pid_t user = fork();
    if (user == 0) {
        unsigned char report[32] = {REPORT_ID};
        close(sv[0]);
        usleep(620000);
        if (write(sv[1], report, sizeof report) < 0) _exit(1);
        usleep(100000);
        shutdown(sv[1], SHUT_RDWR);
        _exit(0);
    }
    use_keyboard(sv[0]);
    bad += expect("text before the saver", got(sv[1], take, 3, 3) && got_picture(sv[1]));
    int frames = 0, texts = 0, last_was_text = 0;
    while (recv(sv[1], buf, sizeof buf, MSG_DONTWAIT) == SCREEN_REPORT_SIZE) {
        for (int i = 0; i < 256; i++) seen[buf[3] * 128 + i] = (unsigned char)~buf[9 + i];
        if (buf[3] == 0) continue;
        last_was_text = memcmp(seen, picture, sizeof seen) == 0;
        if (last_was_text) texts++; else frames++;
    }
    printf("      %d saver frames in 0.42 s, then %d text\n", frames, texts);
    bad += expect("saver frames at their pace, then the text once", frames >= 4 && frames <= 6 && texts == 1 && last_was_text);
    saver_after_ms = 0;
    close(sv[0]);
    close(sv[1]);
    return bad;
}

// Over half an hour of the screen saver, every pixel is lit at some time and none is lit for a minute.
static int check_saver_pixels(void) {
    const unsigned frames = 1800000 / SAVER_FRAME_MS, minute = 60000 / SAVER_FRAME_MS;
    static unsigned lit[SCREEN_BYTES * 8], run[SCREEN_BYTES * 8];
    unsigned char frame[SCREEN_BYTES];
    unsigned longest = 0, never = 0;
    for (unsigned i = 0; i < frames; i++) {
        draw_saver(frame, i);
        for (unsigned p = 0; p < SCREEN_BYTES * 8; p++) {
            unsigned on = frame[p / 8] >> (p % 8) & 1;
            lit[p] += on;
            run[p] = on ? run[p] + 1 : 0;
            if (run[p] > longest) longest = run[p];
        }
    }
    for (unsigned p = 0; p < SCREEN_BYTES * 8; p++) never += lit[p] == 0;
    printf("      %u pixels never lit, at most %u s at once\n", never, longest * SAVER_FRAME_MS / 1000);
    return expect("the saver lights every pixel and leaves none on", never == 0 && longest < minute);
}

// Report an octave with some buttons held, and read back the two lights: O off, D dim, B bright.
static const char *octave_lights(int *sv, int *shown, int octave, unsigned held) {
    static char lights[8];
    unsigned char buf[38] = {REPORT_ID}, light[LED_REPORT_SIZE + 1];
    int n = 0;
    for (int bit = 0; bit < FLAG_BITS; bit++)
        if (bit < 32 && held >> bit & 1) buf[1 + bit / 8] |= (unsigned char)(1 << (bit % 8));
    buf[OCTAVE_BYTE] = (unsigned char)(octave == 1 ? 0 : (octave - 1) * 12 - 7);
    set_octave_lights(sv[0], buf, shown);
    while (n < 7 && recv(sv[1], light, sizeof light, MSG_DONTWAIT) == LED_REPORT_SIZE) {
        lights[n] = light[4] != OCTAVE_DOWN + n ? '?' : light[5] == LIGHT_OFF ? 'O' : light[5] == LIGHT_DIM ? 'D' : 'B';
        n++;
    }
    lights[n] = 0;
    return lights;
}

static int check_octave_lights(void) {
    int sv[2], bad = 0, shown = -1;
    const unsigned down = 1u << OCTAVE_DOWN, up = 1u << OCTAVE_UP, shift = 1u << SHIFT_FLAG;
    const char *want[] = {"OD", "BD", "BD", "BD", "DD", "DB", "DB", "DB", "DB", "DO"};
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0) return 1;
    sent[0] = 0;
    for (int octave = 1; octave <= 10; octave++) {
        char name[60];
        snprintf(name, sizeof name, "octave %d lights %s", octave, want[octave - 1]);
        bad += expect(name, strcmp(octave_lights(sv, &shown, octave, up), want[octave - 1]) == 0);
    }
    bad += expect("octave lights set again on release", strcmp(octave_lights(sv, &shown, 10, 0), "DO") == 0);
    bad += expect("octave lights quiet when nothing changed", octave_lights(sv, &shown, 10, 1u << 9)[0] == 0);
    bad += expect("octave lights left alone during Shift", octave_lights(sv, &shown, 10, shift)[0] == 0 &&
                  octave_lights(sv, &shown, 10, shift | down)[0] == 0);
    bad += expect("octave lights back after Shift", strcmp(octave_lights(sv, &shown, 10, 0), "DO") == 0);
    close(sv[0]);
    close(sv[1]);
    return bad;
}

// helper/test.sh draw BAR TITLE VALUE: print the picture instead of testing.
static void print_picture(void) {
    for (int y = 0; y < SCREEN_HEIGHT; y++) {
        for (int x = 0; x < SCREEN_WIDTH; x++) putchar(picture[y / 8 * SCREEN_WIDTH + x] >> (y % 8) & 1 ? '#' : '.');
        putchar('\n');
    }
}

int main(int argc, char **argv) {
    int bad = 0;
    if (argc == 5 && strcmp(argv[1], "draw") == 0) {
        draw_screen(picture, argv[3], argv[4], atoi(argv[2]));
        print_picture();
        return 0;
    }
    bad += check("first press after connecting", (Report[]){{9, 3}, {-1, 3}}, 2, "+9 -9 ");
    bad += check("unplugged with Shift held", (Report[]){{-1, 0}, {0, 0}}, 2, "+0 -0 ");
    bad += check("released before unplugging", (Report[]){{-1, 0}, {0, 0}, {-1, 0}}, 3, "+0 -0 ");
    bad += check("encoder starts anywhere without a turn", (Report[]){{-1, 7}, {-1, 7}}, 2, "");
    bad += check("encoder turns both ways and wraps", (Report[]){{-1, 15}, {-1, 0}, {-1, 15}}, 3, "cc20=1 cc20=127 ");
    bad += check_screen_and_knobs();
    bad += check_octave_lights();
    bad += check_screen_saver();
    bad += check_saver_pixels();
    printf(bad ? "%d failed\n" : "all passed\n", bad);
    return bad != 0;
}
