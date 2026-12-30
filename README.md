# M32 for MPC

Use a Native Instruments Komplete Kontrol M32 as a full controller for a standalone Akai MPC.

## What it does

The M32's keys, strips, and pedal already play MPC tracks over USB. This project adds everything else:

- **Knobs** drive all 16 Q-Links, an 8-track mixer, and a page of track and sequencer controls. They turn endlessly.
- **The screen** shows the knob you touch, what a button just did, and otherwise the current track and tempo.
- **The 4-D encoder** works as the MPC's data wheel and cursor keys.
- **The buttons** run transport, undo, tap tempo, mute, solo, and mode changes.
- **The button lights** follow the MPC: Play, Rec, Loop, Metro, Arp, and Ideas show their current state.

## What you need

- An Akai MPC running MPC OS 3.11 or later in standalone mode: a Gen 1 model such as the MPC One+ or Live II, or a Gen 2 model such as the Live III or One G2.
- A Komplete Kontrol M32, connected to the MPC by USB.
- A USB drive, an SD card, or a computer on the same network, to copy a folder onto the MPC.

## Install

1. Download the zip for your MPC from the [latest release](../../releases/latest) and unzip it:
   - **Gen 1:** `Komplete-Kontrol-M32-<version>-mpc-armv7.zip`
   - **Gen 2:** `Komplete-Kontrol-M32-<version>-mpc-aarch64.zip`
2. If you installed version 1.4.0 or earlier, delete the old **Komplete Kontrol M32** folder from `MPC Documents/Devices` on the MPC. The MPC loads only one copy of each script.
3. Put the **Komplete-Kontrol-M32** folder on the MPC in one of the ways below.
4. On the MPC, open **Preferences > Enhancements**. Turn on **Enable Enhancements**, then **Unverified Controller Scripts**.
5. Connect the M32 by USB.

The screen shows **Komplete Kontrol M32 connected** with **helper started**, then **M32 buttons and encoder connected**.

### With a USB drive or SD card

1. Copy the **Komplete-Kontrol-M32** folder from the unzipped files to the drive or card, and plug it into the MPC.
2. In the MPC's browser, copy the folder to **MPC Documents/Devices** on the **User** drive (the MPC's internal storage). If `Devices` doesn't exist yet, create it.

### Over the network

1. In **Preferences > Enhancements** on the MPC, turn on **Network SMB File Share** and set a password.
2. On a computer on the same network, open `\\<mpc-address>` in Windows File Explorer, or `smb://<mpc-address>` from **Go > Connect to Server** in the macOS Finder. Sign in as `mpc` with that password.
3. Open the share for the internal storage (`Storage` on an MPC One+), and copy the **Komplete-Kontrol-M32** folder into `MPC Documents/Devices`.

### With the installer

If you reach your MPC over SSH as root, the installer finds the `Devices` folder, checks the files, and restarts the MPC app for you. Save your project, then run these from the folder that holds the unzipped files:

```sh
scp -r Komplete-Kontrol-M32-<version> root@<mpc-address>:/tmp/
ssh -t root@<mpc-address> sh /tmp/Komplete-Kontrol-M32-<version>/install.sh
```

The installer updates only folders it installed itself. If you copied the folder by hand before, delete it first.

### Updating

- **With the installer:** run the new version's installer. If you edited a script, the installer keeps your copy next to the new one, as `<script>.lua.edited-<version>`.
- **By hand:** replace the folder, then restart the MPC app. The launcher starts the helper once per app start.
- **After you edit a script:** turn Unverified Controller Scripts off and on again. The MPC reloads the scripts.

### Uninstalling

Run `uninstall.sh` from the installed folder over SSH, or delete the **Komplete-Kontrol-M32** folder and restart the MPC app.

## Controls

### Knobs

The M32's eight knobs have four pages. Switch pages on the keyboard with **<** and **>**. Each of those buttons lights up when there is a page in its direction.

| Page | Job | Knobs 1–4 | Knobs 5–8 |
| --- | --- | --- | --- |
| 1 | Q-Links | Bank 1, top to bottom | Bank 2, top to bottom |
| 2 | Q-Links | Bank 3, top to bottom | Bank 4, top to bottom |
| 3 | Mixer | Track volumes 1–4 of the group | Track volumes 5–8 of the group |
| 4 | Perform | Track, Preset, Volume, Pan | Send 1, Send 2, Swing, Bar |

The Mixer page controls the group of eight tracks that holds the current track: tracks 1–8, 9–16, and so on. Select a track in another group and the knobs follow.

The Perform page works on the current track:

| Knob | Control |
| --- | --- |
| 1 | Track: select the previous or next track |
| 2 | Preset: step through the plugin's presets |
| 3 | Volume |
| 4 | Pan |
| 5 | Send 1 |
| 6 | Send 2 |
| 7 | Swing |
| 8 | Bar: move the playhead by bars |

Every knob moves its target from the target's current value, so nothing jumps when you switch pages or tracks. The knobs have no end stops, and about one turn covers a target's full range. Tempo moves by 1 BPM per click and sequence length by 1 bar. Track, Preset, and Bar move one step every six clicks.

### Screen

The M32's screen follows what you do:

![Four M32 screens: the current track with the tempo and knob page, a track's volume, the Loop button, and the screen saver](docs/m32-screen.png)

- **At rest**, it shows the current track, with the tempo and the knob page above it.
- **Touch or turn a knob**, and it shows the knob's name, value, and level until three seconds after you let go.
- **Press Loop, Metro, Arp, Tempo, or a preset button**, or mute or solo a track, and it shows the result for two seconds.
- **Switch pages**, and it shows the page's name.
- **After three minutes without use**, a field of stars flies past. Touch a knob or press a button to return.

To change how long the screen saver waits, edit `screenSaverMinutes` in `kompleteKontrolM32.lua` and reload the scripts. Set it to `0` to turn the screen saver off.

### Using the keyboard's own knobs and screen

To leave the knobs and the screen to the keyboard, set `useScreen` to `false` in `kompleteKontrolM32.lua` and reload the scripts. The knobs then send the MIDI messages you set in Komplete Kontrol, and messages for the Mixer and Perform pages appear on the MPC screen. The script detects Absolute and Relative mode from the values the knobs send.

- **Absolute**, the M32's default: each knob stops at both ends, and a full turn covers the target's full range. When a knob and its target start at different places, the target moves a little faster or slower than the knob until the two line up. A full turn covers 60 to 187 BPM for tempo and 1 to 128 bars for sequence length. Edit `qlinkRanges` in the script to use other ranges.
- **Relative**: the knobs have no end stops, and each click moves the target by one small step. To switch, connect the M32 to a computer and open the MIDI Assignment Editor in Komplete Kontrol. Set each knob to **Control Change** and **Relative**, and keep the default CC numbers.

### 4-D encoder

| Action | MPC control |
| --- | --- |
| Turn | Data wheel |
| Push | Data wheel push |
| Tilt up, down, left, or right | Cursor up, down, left, or right |

### Buttons

| M32 button | MPC function |
| --- | --- |
| Shift | Shift |
| Scale | Pad Perform |
| Arp | Arpeggiator on and off |
| Undo | Undo; Shift + Undo = Redo |
| Quantize | Timing Correct |
| Ideas | Clip Launch; press again to return to the previous screen |
| Loop | Loop on and off |
| Metro | Metronome on and off |
| Tempo | Tap tempo |
| Play | Play; Shift + Play = play from the start |
| Rec | Record |
| Stop | Stop; Shift + Stop = return to the start |
| Preset up / down | Previous or next plugin preset |
| < (M) | Previous knob page; Shift + < mutes the current track |
| > (S) | Next knob page; Shift + > solos the current track |
| Browser | Browser |
| Plug-in | Program Edit |
| Track | Main |
| Octave − / + | Shift the keyboard's octave, as usual |

Buttons that map to an MPC button behave like that button, so the MPC's own Shift combinations work from the M32.

### Lights

Buttons that act as an MPC button glow dim and turn bright while you hold them. These lights show state, dim for off and bright for on:

| Light | Bright while |
| --- | --- |
| Play | The MPC plays |
| Rec | The MPC records or waits to record |
| Loop | Loop is on |
| Metro | The metronome is on |
| Arp | The arpeggiator is on |
| Ideas | Clip Launch is open |
| Octave − | The keyboard is below its normal octave; off at the lowest octave |
| Octave + | The keyboard is above its normal octave; off at the highest octave |

## How it works

The M32 talks over USB in two ways. Its MIDI port carries the keys, strips, pedal, and knobs. Its HID interface carries the buttons, the encoder, the lights, and the screen, and MPC controller scripts have no access to HID. A small helper program bridges that gap.

| Part | Role |
| --- | --- |
| `kompleteKontrolM32.ini` / `.lua` | Controller script for the M32's MIDI port. Handles the four knob pages, writes the text for the screen, and starts the helper on load. |
| `kompleteKontrolM32Controls.ini` / `.lua` | Controller script for the helper's port. Handles the encoder, the buttons, and the lights, and passes knob turns on to the main script. |
| `helper/m32helper.c` | Reads the M32's HID reports and sends them as MIDI on an ALSA port named **M32 Controls**. Sets button lights and draws on the screen from the messages the scripts send back. |
| `helper/m32usb.h` | Finds the M32 and talks to its HID interface through Linux's USB device files, the same way on both MPC generations. The keyboard's MIDI port stays with the MPC. |
| `helper/m32screen.h` | The font and layout for the 128×32 screen. |
| `helper/m32saver.h` | The screen saver. |
| `helper/m32launch.c` | A tiny shared library. The main script loads it with `package.loadlib` from its own folder, and its constructor gives the helper execute permission and starts it as a separate process. |

Each piece of native code comes in two builds: `libm32launch.so` and `m32helper` for Gen 1 MPCs (32-bit ARM), and `libm32launch64.so` and `m32helper64` for Gen 2 MPCs (64-bit ARM). The script tries the Gen 1 launcher first and then the Gen 2 one, and the MPC loads whichever matches it.

The helper runs as its own process, one copy at a time. When you unplug the M32, the helper waits, finds the keyboard again on reconnect, and restores the lights, the screen, and the knobs.

On the M32 Controls port, the helper sends a note on or off for each button, encoder push, and encoder tilt, and CC 20 for encoder turns. It accepts one CC per light: the CC number selects the light (0–20) and the value sets it to off (0), dim (4), or bright (7).

When the main script loads, it asks the helper to take over the knobs and the screen. The keyboard then reports knob turns over HID, and the helper sends them as CC 21–28 with relative values. The script sends screen text to the helper as sysex. The comment at the top of `helper/m32helper.c` lists every message.

The keyboard forgets the takeover when you unplug it, and the helper ends it when the MPC app closes. The helper never writes the keyboard's settings or firmware.

## Building the helper

`helper/out` holds prebuilt binaries for both generations, and each release zip holds the pair for its own. To build them yourself, use Ubuntu or WSL with both ARM cross compilers and the ALSA headers:

```sh
sudo apt install gcc-arm-linux-gnueabihf gcc-aarch64-linux-gnu libasound2-dev file
```

Each build links against the MPC's own ALSA library. Copy it from a Gen 1 MPC, a Gen 2 MPC or both, then pass the folders to the build script, Gen 1 first. A `-` skips a generation:

```sh
mkdir gen1-lib
scp root@<gen1-mpc-address>:/usr/lib/libasound.so.2 gen1-lib/
helper/build.sh gen1-lib -
```

The script writes the helper and launcher for each generation to `helper/out` and prints each file's type, library dependencies, and highest glibc version.

`helper/test.sh` tests the helper and its launcher on the computer, with a simulated keyboard. It needs `gcc` and the ALSA headers. Run it as root to include the USB test, which plugs the simulated keyboard into Linux's virtual USB port.

## Building the release

`tools/make_release.py` writes both release zips to `dist`. It uses the packager for controller scripts with a program from Open MPC's [mpc-vst-plugins](https://github.com/open-mpc/mpc-vst-plugins):

```sh
python tools/make_release.py <version> --packager <mpc-vst-plugins folder>
```

## Troubleshooting

**Script errors.** Watch the MPC's log over SSH while you reload the scripts, or open the journal view in the MPC's Developer Panel:

```sh
ssh root@<mpc-address> journalctl -f
```

**Helper problems.** The helper logs to `/tmp/m32helper.log` on the MPC:

```sh
ssh root@<mpc-address> cat /tmp/m32helper.log
```

A healthy log shows the sequencer port opening, the USB device the helper reads, and **screen and knobs taken over**.

**The screen shows "helper failed".** Check that you installed the zip for your MPC's generation, and that the launcher and the helper sit in the same folder as `kompleteKontrolM32.lua`.

**The scripts stop loading after an MPC crash.** MPC turns enhancements off when it restarts from a crash. Turn on **Enable Enhancements** and **Unverified Controller Scripts** again.

**The knobs work, and the buttons and the screen do nothing.** Read the helper log, then restart the MPC app so the launcher starts the helper again.

**A button shows "M32 button N" on the screen.** That button has no job yet. To assign one, add its number to `buttonNotes` in `kompleteKontrolM32Controls.lua` with the name of an MPC control surface button.

## Credits

These projects documented the M32 and its close relative, the A49: [My Kontrol](https://github.com/Gori/my-kontrol), [kontrol-rs](https://github.com/UncleAndy/kontrol-rs), and [piano-appliance](https://github.com/Finnerdespin/piano-appliance).

## License

MIT. See [LICENSE](LICENSE).
