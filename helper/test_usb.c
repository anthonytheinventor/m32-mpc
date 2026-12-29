// The real m32helper for test_usb.py, with the ALSA sequencer replaced: the MIDI it sends is printed,
// and the messages it gets come from standard input, one byte string in hex per line.
#define _GNU_SOURCE
#include <alsa/asoundlib.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int fake_open(snd_seq_t **h, const char *n, int s, int m) { (void)n; (void)s; (void)m; *h = (snd_seq_t *)1; return 0; }
static int fake_name(snd_seq_t *h, const char *n) { (void)h; (void)n; return 0; }
static int fake_port(snd_seq_t *h, const char *n, unsigned c, unsigned t) { (void)h; (void)n; (void)c; (void)t; return 0; }
static int fake_count(snd_seq_t *h, short e) { (void)h; (void)e; return 1; }
static int fake_poll(snd_seq_t *h, struct pollfd *p, unsigned n, short e) {
    (void)h; (void)n; (void)e;
    *p = (struct pollfd){.fd = 0, .events = POLLIN};
    return 1;
}

static int fake_output(snd_seq_t *h, snd_seq_event_t *ev) {
    (void)h;
    if (ev->type == SND_SEQ_EVENT_CONTROLLER) printf("cc%u=%d\n", ev->data.control.param, ev->data.control.value);
    else printf("%s%d\n", ev->type == SND_SEQ_EVENT_NOTEON ? "+" : "-", ev->data.note.note);
    fflush(stdout);
    return 0;
}

// Sysex, or a CC when the bytes start with B0.
static int fake_input(snd_seq_t *h, snd_seq_event_t **out) {
    static snd_seq_event_t ev;
    static unsigned char bytes[300];
    char line[700];
    size_t n = 0;
    unsigned value;
    (void)h;
    struct pollfd p = {.fd = 0, .events = POLLIN};
    if (poll(&p, 1, 0) <= 0) return -EAGAIN;
    for (size_t i = 0; i < sizeof line - 1; i++) {
        if (read(0, line + i, 1) != 1) _exit(3);      // the test has ended
        if (line[i] == '\n') { line[i] = 0; break; }
    }
    for (char *c = line; sscanf(c, "%2x", &value) == 1; c += 2) bytes[n++] = (unsigned char)value;
    snd_seq_ev_clear(&ev);
    if (bytes[0] == 0xB0) snd_seq_ev_set_controller(&ev, 0, bytes[1], bytes[2]);
    else snd_seq_ev_set_sysex(&ev, n, bytes);
    *out = &ev;
    return 0;
}

#define snd_seq_open fake_open
#define snd_seq_set_client_name fake_name
#define snd_seq_create_simple_port fake_port
#define snd_seq_poll_descriptors_count fake_count
#define snd_seq_poll_descriptors fake_poll
#define snd_seq_event_output_direct fake_output
#define snd_seq_event_input fake_input
#include "m32helper.c"
