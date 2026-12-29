// Talks to the M32's HID interface through Linux's USB device files (/dev/bus/usb). Both MPC
// generations have these. Gen 2 MPCs have no /dev/hidraw.
//
// The helper claims only the HID interface, so the MPC keeps the keyboard's MIDI ports.

#ifndef M32USB_H
#define M32USB_H

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/usbdevice_fs.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define USB_VENDOR 0x17CC
#define USB_PRODUCT 0x1860
#define USB_DEVICES "/sys/bus/usb/devices"
#define USB_PACKET 64                /* the M32's packet size; each report it sends fits in one */
#define USB_READS 4                  /* reads kept waiting, so no report is missed */
#define USB_WRITE_TIMEOUT_MS 5000
#define USB_MAX_ERRORS 10            /* failed reads in a row before the keyboard counts as gone */

#define KEYBOARD_READY POLLOUT       /* what poll() reports when a read has finished */

static int usb_interface = -1;
static unsigned char usb_in, usb_out;             /* endpoint addresses */
static struct usbdevfs_urb usb_read_request[USB_READS];
static unsigned char usb_read_data[USB_READS][USB_PACKET];
static int usb_errors;

// Find the HID interface and its two interrupt endpoints in the device's descriptors.
static int usb_parse(const unsigned char *d, size_t length) {
    int interface = -1;
    usb_interface = -1;
    usb_in = usb_out = 0;
    for (size_t i = 0; i + 2 <= length && d[i] >= 2 && i + d[i] <= length; i += d[i]) {
        if (d[i + 1] == 4 && d[i] >= 9)                                  // interface: class 3 is HID
            interface = d[i + 5] == 3 && d[i + 3] == 0 ? d[i + 2] : -1;
        if (d[i + 1] == 5 && d[i] >= 7 && interface >= 0 && (d[i + 3] & 3) == 3) {   // interrupt endpoint
            if (d[i + 2] & 0x80) usb_in = d[i + 2];
            else usb_out = d[i + 2];
            usb_interface = interface;
        }
        if (usb_in && usb_out) return 1;
    }
    return 0;
}

// A number from one of the device's files, or -1. strtol and scanf would need a newer C library than
// Open MPC's catalog allows.
static int usb_number(const char *folder, const char *name, int base) {
    static const char digits[] = "0123456789abcdef";
    char path[400], text[32] = "";
    snprintf(path, sizeof path, USB_DEVICES "/%s/%s", folder, name);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char *c = fgets(text, sizeof text, f);
    fclose(f);
    int number = -1;
    for (const char *d; c && *c && (d = strchr(digits, *c)) != NULL && d - digits < base; c++)
        number = (number < 0 ? 0 : number * base) + (int)(d - digits);
    return number;
}

static int usb_start_read(int fd, struct usbdevfs_urb *request) {
    int i = (int)(request - usb_read_request);
    memset(request, 0, sizeof *request);
    request->type = USBDEVFS_URB_TYPE_INTERRUPT;
    request->endpoint = usb_in;
    request->buffer = usb_read_data[i];
    request->buffer_length = USB_PACKET;
    return ioctl(fd, USBDEVFS_SUBMITURB, request);
}

// Give the interface back to the system, as it was before. Safe in a signal handler.
static void usb_release(int fd) {
    unsigned interface = (unsigned)usb_interface;
    struct usbdevfs_ioctl connect = {.ifno = usb_interface, .ioctl_code = USBDEVFS_CONNECT};
    ioctl(fd, USBDEVFS_RELEASEINTERFACE, &interface);
    ioctl(fd, USBDEVFS_IOCTL, &connect);
}

// Take the interface from the system's own driver. Another program that uses it keeps it.
static int usb_claim(int fd) {
    unsigned char descriptors[1024];
    ssize_t length = read(fd, descriptors, sizeof descriptors);
    if (length < 0) return -1;
    if (!usb_parse(descriptors, (size_t)length)) {
        errno = ENXIO;
        return -1;
    }
    struct usbdevfs_disconnect_claim claim = {.interface = (unsigned)usb_interface,
                                              .flags = USBDEVFS_DISCONNECT_CLAIM_EXCEPT_DRIVER,
                                              .driver = "usbfs"};
    if (ioctl(fd, USBDEVFS_DISCONNECT_CLAIM, &claim) != 0) return -1;
    usb_errors = 0;
    for (int i = 0; i < USB_READS; i++)
        if (usb_start_read(fd, &usb_read_request[i]) != 0) {
            int error = errno;
            usb_release(fd);
            errno = error;
            return -1;
        }
    return 0;
}

// Find the M32 and claim it. Returns an open fd, or -1 with errno set: ENODEV if there is no M32.
static int keyboard_open(char *path, size_t n) {
    path[0] = 0;
    DIR *d = opendir(USB_DEVICES);
    if (!d) return -1;
    struct dirent *e;
    int fd = -1, error = ENODEV;
    while (fd < 0 && (e = readdir(d)) != NULL) {
        if (usb_number(e->d_name, "idVendor", 16) != USB_VENDOR || usb_number(e->d_name, "idProduct", 16) != USB_PRODUCT)
            continue;
        snprintf(path, n, "/dev/bus/usb/%03d/%03d", usb_number(e->d_name, "busnum", 10), usb_number(e->d_name, "devnum", 10));
        fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd >= 0 && usb_claim(fd) == 0) break;
        error = errno;
        if (fd >= 0) close(fd);
        fd = -1;
    }
    closedir(d);
    errno = error;
    return fd;
}

static void keyboard_close(int fd) {
    usb_release(fd);
    close(fd);
}

// Read one report. Returns its length, or -1 with errno set: EAGAIN if there is none yet.
static ssize_t keyboard_read(int fd, unsigned char *data, size_t size) {
    struct usbdevfs_urb *done = NULL;
    if (ioctl(fd, USBDEVFS_REAPURBNDELAY, &done) != 0) return -1;
    int status = done->status, length = done->actual_length;
    if (status == 0) {
        usb_errors = 0;
        if ((size_t)length > size) length = (int)size;
        memcpy(data, done->buffer, (size_t)length);
    } else {
        if (status == -ENODEV || status == -ESHUTDOWN || status == -ENOENT || ++usb_errors >= USB_MAX_ERRORS) {
            errno = -status;
            return -1;
        }
        unsigned endpoint = usb_in;
        if (status == -EPIPE) ioctl(fd, USBDEVFS_CLEAR_HALT, &endpoint);
    }
    if (usb_start_read(fd, done) != 0 && status != 0) return -1;
    if (status == 0) return length;
    errno = EAGAIN;
    return -1;
}

// Send one report. Returns its length, or -1 with errno set.
static ssize_t keyboard_write(int fd, const void *data, size_t size) {
    struct usbdevfs_bulktransfer report = {
        .ep = usb_out, .len = (unsigned)size, .timeout = USB_WRITE_TIMEOUT_MS, .data = (void *)(size_t)data};
    int sent = ioctl(fd, USBDEVFS_BULK, &report);
    if (sent < 0 && errno == EPIPE) {
        unsigned endpoint = usb_out;
        ioctl(fd, USBDEVFS_CLEAR_HALT, &endpoint);
        errno = EPIPE;
    }
    return sent;
}

#endif
