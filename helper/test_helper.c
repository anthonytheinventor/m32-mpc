// Tests m32helper.c on a PC: a socket pair stands in for the keyboard, and the ALSA calls are
// replaced here so the MIDI it sends can be read back. Run helper/test.sh.
#define main m32helper_main
#include "m32helper.c"
#undef main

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

int main(void) {
    int bad = 0;
    bad += check("first press after connecting", (Report[]){{9, 3}, {-1, 3}}, 2, "+9 -9 ");
    bad += check("unplugged with Shift held", (Report[]){{-1, 0}, {0, 0}}, 2, "+0 -0 ");
    bad += check("released before unplugging", (Report[]){{-1, 0}, {0, 0}, {-1, 0}}, 3, "+0 -0 ");
    bad += check("encoder starts anywhere without a turn", (Report[]){{-1, 7}, {-1, 7}}, 2, "");
    bad += check("encoder turns both ways and wraps", (Report[]){{-1, 15}, {-1, 0}, {-1, 15}}, 3, "cc20=1 cc20=127 ");
    printf(bad ? "%d failed\n" : "all passed\n", bad);
    return bad != 0;
}
