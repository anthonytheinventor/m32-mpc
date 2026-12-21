# M32 for MPC

Use a Native Instruments Komplete Kontrol M32 as a full controller for a standalone Akai MPC.

## What it does

The M32's keys, strips, and pedal already play MPC tracks over USB. This project adds everything else:

- **Knobs** drive all 16 Q-Links, an 8-track mixer, and a page of track and sequencer controls.
- **The 4-D encoder** works as the MPC's data wheel and cursor keys.
- **The buttons** run transport, undo, tap tempo, mute, solo, and mode changes.
- **The button lights** follow the MPC: Play, Rec, Loop, Metro, Arp, and Ideas show their current state.

## What you need

- An Akai MPC running MPC 3 in standalone mode. The prebuilt helper targets the 32-bit ARM models, such as the MPC One+.
- A Komplete Kontrol M32, connected to the MPC by USB.
- SSH access to the MPC as root, for the install.

## Install

The MPC loads controller scripts from the `Devices` folder of MPC Documents on its internal storage:

```
/media/acvs-content/MPC Documents/Devices
```

Copy these files there:

| File | Destination |
| --- | --- |
| `kompleteKontrolM32.ini` | `Devices/` |
| `kompleteKontrolM32.lua` | `Devices/` |
| `kompleteKontrolM32Controls.ini` | `Devices/` |
| `kompleteKontrolM32Controls.lua` | `Devices/` |
| `helper/out/m32helper` | `Devices/m32/` |
| `helper/out/libm32launch.so` | `Devices/m32/` |

`m32helper` needs execute permission, so copy the files over SSH. Run these commands from the repository folder, with your MPC's address in place of `<mpc-address>`:

```sh
MPC="root@<mpc-address>"
DEVICES="/media/acvs-content/MPC Documents/Devices"

ssh "$MPC" "mkdir -p '$DEVICES/m32'"

for f in kompleteKontrolM32.ini kompleteKontrolM32.lua \
         kompleteKontrolM32Controls.ini kompleteKontrolM32Controls.lua; do
    ssh "$MPC" "cat > '$DEVICES/$f'" < "$f"
done

for f in m32helper libm32launch.so; do
    ssh "$MPC" "cat > '$DEVICES/m32/$f'" < "helper/out/$f"
done

ssh "$MPC" "chmod 755 '$DEVICES/m32/m32helper'"
```

Then, on the MPC:

1. Open Preferences and turn on **Unverified Controller Scripts**.
2. Connect the M32 by USB.

The screen shows **Komplete Kontrol M32 connected** with **helper started**, then **M32 buttons and encoder connected**.

### Updating

- After you change a script, turn Unverified Controller Scripts off and on again. The MPC reloads the scripts.
- After you replace `m32helper`, restart the MPC app. The launcher starts the helper once per app start.

### Using a different folder

`kompleteKontrolM32.lua` holds the full path to `libm32launch.so` in the `helperLauncher` constant near the top of the file. Edit that line if your Devices folder lives somewhere else. The launcher looks for `m32helper` in its own folder, so keep the two files together.

## Controls

### Knobs

The M32's eight knobs have four pages. Switch pages on the keyboard with **<** and **>**.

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

Every knob moves its target from the target's current value, so nothing jumps when you switch pages or tracks.

#### Relative mode

Out of the box, each M32 knob sends an Absolute value from 0 to 127 and stops sending at either end of that range. Relative mode removes those end stops. To switch:

1. Connect the M32 to a computer and open the MIDI Assignment Editor in Komplete Kontrol.
2. Set each knob to **Control Change** and **Relative**. Keep the default CC numbers.

The script detects the mode from the values the knobs send and shows **M32 knobs: Relative** on the MPC screen when it picks up Relative mode. Both modes work with no changes on the MPC.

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
| Play | Play |
| Rec | Record |
| Stop | Stop |
| Preset up / down | Next or previous plugin preset |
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

## How it works

The M32 talks over USB in two ways. Its MIDI port carries the keys, strips, pedal, and knobs. Its HID interface carries the buttons, the encoder, and the lights, and MPC controller scripts have no access to HID. A small helper program bridges that gap.

| Part | Role |
| --- | --- |
| `kompleteKontrolM32.ini` / `.lua` | Controller script for the M32's MIDI port. Handles the four knob pages and starts the helper on load. |
| `kompleteKontrolM32Controls.ini` / `.lua` | Controller script for the helper's port. Handles the encoder, the buttons, and the lights. |
| `helper/m32helper.c` | Reads the M32's HID reports and sends them as MIDI on an ALSA port named **M32 Controls**. Sets button lights from the CCs the script sends back. |
| `helper/m32launch.c` | A tiny shared library. The main script loads it with `package.loadlib`, and its constructor starts `m32helper` as a separate process. |

The helper runs as its own process, one copy at a time. When you unplug the M32, the helper waits, finds the keyboard again on reconnect, and restores the lights.

On the M32 Controls port, the helper sends a note on or off for each button, encoder push, and encoder tilt, and CC 20 for encoder turns. It accepts one CC per light: the CC number selects the light (0–20) and the value sets it to off (0), dim (4), or bright (7).

The helper only reads the keyboard and sets button lights. It never writes the keyboard's settings or firmware.

## Building the helper

`helper/out` holds prebuilt binaries for ARMv7 hard-float. To build them yourself, use Ubuntu or WSL with the ARM cross compiler and the ALSA headers:

```sh
sudo apt install gcc-arm-linux-gnueabihf libasound2-dev file
```

The build links against the MPC's own ALSA library. Copy it from the MPC, then pass its folder to the build script:

```sh
mkdir mpc-lib
scp root@<mpc-address>:/usr/lib/libasound.so.2 mpc-lib/
helper/build.sh mpc-lib
```

The script writes `m32helper` and `libm32launch.so` to `helper/out` and prints each file's type, library dependencies, and highest glibc version.

## Troubleshooting

**Script errors.** Watch the MPC's log over SSH while you reload the scripts, or open the journal view in the MPC's Developer Panel:

```sh
ssh root@<mpc-address> journalctl -f
```

**Helper problems.** The helper logs to `/tmp/m32helper.log` on the MPC:

```sh
ssh root@<mpc-address> cat /tmp/m32helper.log
```

A healthy log shows the sequencer port opening, then the `hidraw` device the helper reads.

**The screen shows "helper failed".** Check that `libm32launch.so` sits at the path in `helperLauncher`, next to `m32helper`, and that `m32helper` has execute permission.

**The knobs work and the buttons do nothing.** Read the helper log, then restart the MPC app so the launcher starts the helper again.

**A button shows "M32 button N" on the screen.** That button has no job yet. To assign one, add its number to `buttonNotes` in `kompleteKontrolM32Controls.lua` with the name of an MPC control surface button.
