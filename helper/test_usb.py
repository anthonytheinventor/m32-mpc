"""Tests the helper's USB access against Linux itself: a simulated M32 on a virtual USB port (USB/IP).

  sudo python3 test_usb.py PROGRAM...

PROGRAM is test_usb.c, built, with anything needed to run it before it. Needs the vhci_hcd and usbhid
kernel modules. No MPC, keyboard or usbip tools needed. test.sh runs this when it can.
"""
import glob
import os
import select
import signal
import socket
import struct
import subprocess
import sys
import threading
import time

VHCI = "/sys/devices/platform/vhci_hcd.0"
DEVICE = bytes([18, 1, 0, 2, 0xEF, 2, 1, 64, 0xCC, 0x17, 0x60, 0x18, 0x45, 0, 1, 2, 3, 1])
# A vendor page with the report sizes of the real keyboard: 38 bytes in; 22, 3 and 265 bytes out.
HID_REPORT = bytes([6, 1, 0xFF, 9, 1, 0xA1, 1, 0x15, 0, 0x26, 0xFF, 0, 0x75, 8]) + b"".join(
    bytes([0x85, rid, 9, 2, 0x96, n & 255, n >> 8, kind, 2])
    for rid, n, kind in ((1, 37, 0x81), (0x80, 21, 0x91), (0xA0, 2, 0x91), (0xE0, 264, 0x91))) + bytes([0xC0])


def interface(number, endpoints, cls, sub=0):
    return bytes([9, 4, number, 0, endpoints, cls, sub, 0, 0])


def endpoint(address, kind, interval):
    return bytes([7, 5, address, kind, 64, 0, interval])


# The M32's layout: audio control, MIDI, HID, firmware update.
BODY = (bytes([8, 11, 0, 2, 1, 1, 0, 0]) + interface(0, 0, 1, 1) + interface(1, 2, 1, 3) + endpoint(2, 2, 0) + endpoint(0x82, 2, 0)
        + interface(2, 2, 3) + bytes([9, 0x21, 0x11, 1, 0, 1, 0x22]) + struct.pack("<H", len(HID_REPORT))
        + endpoint(0x81, 3, 1) + endpoint(1, 3, 1) + interface(3, 0, 0xFE, 1))
CONFIG = bytes([9, 2]) + struct.pack("<H", 9 + len(BODY)) + bytes([4, 1, 0, 0x80, 240]) + BODY


class Keyboard:
    """A simulated M32. written holds the reports the helper sent; press() and friends send one."""

    def __init__(self, stall_reads=0):
        self.written, self.reads, self.queue = [], [], []
        self.stall_reads = stall_reads
        self.most_reads = 0
        self.lock = threading.Lock()
        self.sock, theirs = socket.socketpair()
        for line in open(VHCI + "/status").read().splitlines()[1:]:
            hub, port, status = line.split()[:3]
            if hub == "hs" and int(status) == 4:
                break
        else:
            sys.exit("no free virtual USB port")
        self.port = int(port)
        with open(VHCI + "/attach", "w") as f:
            f.write(f"{self.port} {theirs.fileno()} {0x10001} 2")
        theirs.close()
        threading.Thread(target=self.serve, daemon=True).start()

    def unplug(self):
        with open(VHCI + "/detach", "w") as f:
            f.write(str(self.port))
        self.sock.close()

    def receive(self, n):
        data = b""
        while len(data) < n:
            part = self.sock.recv(n - len(data))
            if not part:
                raise OSError
            data += part
        return data

    def reply(self, seq, data=b"", status=0, length=None):
        self.sock.sendall(struct.pack(">IIIIIiiiiiQ", 3, seq, 0, 0, 0, status, len(data) if length is None else length, 0, -1, 0, 0) + data)

    def control(self, setup):
        kind, request, value, index, size = struct.unpack("<BBHHH", setup)
        if request == 6:
            what = value >> 8
            if kind == 0x81 and what == 0x22:
                return HID_REPORT[:size]
            strings = {0: b"\x09\x04", 1: "Native Instruments".encode("utf-16le"), 2: "KOMPLETE KONTROL M32".encode("utf-16le")}
            text = strings.get(value & 255, "TEST".encode("utf-16le"))
            return {1: DEVICE, 2: CONFIG, 3: bytes([len(text) + 2, 3]) + text}.get(what, b"")[:size] if what in (1, 2, 3) else None
        if kind & 0x80:
            return bytes(size)
        return b""

    def serve(self):
        try:
            while True:
                command, seq, _, incoming, ep = struct.unpack(">IIIII", self.receive(20))
                rest = self.receive(28)
                if command == 2:                                   # cancel a transfer
                    target = struct.unpack(">I", rest[:4])[0]
                    with self.lock:
                        found = target in self.reads
                        if found:
                            self.reads.remove(target)
                        self.sock.sendall(struct.pack(">IIIIIi24x", 4, seq, 0, 0, 0, -104 if found else 0))
                    continue
                size = struct.unpack(">i", rest[4:8])[0]
                data = self.receive(size) if not incoming and size > 0 else b""
                with self.lock:
                    if ep == 0:
                        answer = self.control(rest[20:28])
                        if answer is None:
                            self.reply(seq, status=-32)
                        else:
                            self.reply(seq, answer if incoming else b"", length=None if incoming else size)
                    elif incoming:
                        self.reads.append(seq)
                        self.most_reads = max(self.most_reads, len(self.reads))
                        self.flush()
                    else:
                        self.written.append(data)
                        self.reply(seq, length=size)
        except (OSError, ValueError):
            pass

    def flush(self):
        while self.reads and self.stall_reads:
            self.stall_reads -= 1
            self.reply(self.reads.pop(0), status=-71)              # a transmission error
        while self.reads and self.queue:
            self.reply(self.reads.pop(0), self.queue.pop(0))

    def report(self, buttons=(), encoder=0, knobs=(0,) * 8):
        r = bytearray(38)
        r[0] = 1
        for b in buttons:
            r[1 + b // 8] |= 1 << b % 8
        r[6:22] = struct.pack("<8H", *knobs)
        r[24], r[37] = encoder, 41
        with self.lock:
            self.queue.append(bytes(r))
            self.flush()


def wait_for(test, seconds=8):
    end = time.time() + seconds
    while time.time() < end:
        if test():
            return True
        time.sleep(0.01)
    return False


def driver():
    for d in glob.glob("/sys/bus/usb/devices/*/idProduct"):
        if open(d).read().strip() == "1860":
            for i in glob.glob(os.path.dirname(d) + "/*:1.2/driver"):
                return os.path.basename(os.readlink(i))
    return None


class Helper:
    def __init__(self, program):
        self.midi, self.log = [], []
        self.p = subprocess.Popen(program, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        for stream, lines in ((self.p.stdout, self.midi), (self.p.stderr, self.log)):
            threading.Thread(target=lambda s=stream, l=lines: [l.append(x.strip()) for x in s], daemon=True).start()

    def tell(self, *messages):
        for m in messages:
            self.p.stdin.write(m.hex() + "\n")
        self.p.stdin.flush()

    def logged(self, text):
        return sum(text in line for line in self.log)


bad = 0


def expect(name, ok, detail=""):
    global bad
    bad += not ok
    print(("ok    " if ok else "FAIL  ") + name + ("" if ok else f": {detail}"), flush=True)


def main(program):
    take, give = bytes([0xA0, 3, 4]), bytes([0xA0, 7, 0])
    sysex = lambda body: b"\xF0\x7DM32" + body + b"\xF7"
    h = Helper(program)
    k = other = None
    try:
        expect("waits without a keyboard", wait_for(lambda: h.logged("waiting for the keyboard")), h.log)
        h.tell(sysex(b"\x01"), sysex(b"\x03\x33Cutoff\n40%"), bytes([0xB0, 9, 7]))
        k = Keyboard()
        expect("finds the keyboard when it is plugged in", wait_for(lambda: h.logged("reading /dev/bus/usb")), h.log)
        expect("takes only the HID interface", wait_for(lambda: driver() == "usbfs"), driver())
        expect("light, takeover and picture arrive whole", wait_for(lambda: len(k.written) >= 4)
               and [w[0] for w in k.written[-4:]] == [0x80, 0xA0, 0xE0, 0xE0] and [len(w) for w in k.written[-4:]] == [22, 3, 265, 265]
               and k.written[-3] == take, [(w[:6].hex(), len(w)) for w in k.written])

        h.midi.clear()
        k.report()
        k.report([10])
        k.report()
        k.report(encoder=1)
        k.report(encoder=1, knobs=(0, 0, 80, 0, 0, 0, 0, 0))
        expect("buttons, encoder and knobs", wait_for(lambda: len(h.midi) >= 4) and h.midi == ["+10", "-10", "cc20=1", "cc23=10"], h.midi)

        h.midi.clear()
        for i in range(300):
            k.report([9] if i % 2 == 0 else [], encoder=1, knobs=(0, 0, 80, 0, 0, 0, 0, 0))
        expect("300 fast reports, none lost", wait_for(lambda: len(h.midi) >= 300) and h.midi == ["+9", "-9"] * 150, len(h.midi))
        expect("several reads wait at once", k.most_reads == 4, k.most_reads)

        k.report([0], encoder=1, knobs=(0, 0, 80, 0, 0, 0, 0, 0))
        wait_for(lambda: h.midi[-1] == "+0")
        h.midi.clear()
        k.unplug()
        expect("unplugged with a button down", wait_for(lambda: len(h.midi) >= 2) and h.midi == ["-0", "cc29=0"], h.midi)

        h.midi.clear()
        k = Keyboard(stall_reads=3)
        expect("replugged: lights, takeover and picture again", wait_for(lambda: len(k.written) >= 4)
               and [w[0] for w in k.written[-4:]] == [0x80, 0xA0, 0xE0, 0xE0], [w[:3].hex() for w in k.written])
        k.report([11])
        expect("reads go on after transmission errors", wait_for(lambda: "+11" in h.midi), (h.midi, h.log))
        used = time.process_time(), sum(os.times()[2:4])
        cpu = lambda: sum(int(x) for x in open(f"/proc/{h.p.pid}/stat").read().rsplit(")", 1)[1].split()[11:13])
        before = cpu()
        time.sleep(1)
        expect("rests when nothing happens", cpu() - before <= 5, cpu() - before)

        h.p.send_signal(signal.SIGTERM)
        expect("stops when told", wait_for(lambda: h.p.poll() is not None) and h.p.returncode == 0, h.p.returncode)
        expect("gives the screen and knobs back", wait_for(lambda: k.written[-1] == give), k.written[-1][:4].hex())
        expect("gives the interface back to the system", wait_for(lambda: driver() == "usbhid"), driver())

        h = Helper(program)
        expect("starts with the keyboard already plugged in", wait_for(lambda: h.logged("reading /dev/bus/usb")), h.log)
        h.p.kill()
        h.p.wait()
        h = Helper(program)
        expect("starts again after it was killed", wait_for(lambda: h.logged("reading /dev/bus/usb")), h.log)
    finally:
        h.p.kill()
        if k:
            k.unplug()
    print(f"{bad} failed" if bad else "all passed")
    return bad != 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
