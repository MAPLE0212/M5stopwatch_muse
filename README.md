# M5Stack StopWatch × Muse

Put Meta's [Muse Gadget SDK](https://github.com/facebookincubator/muse-gadget-sdk) on the
M5Stack StopWatch (C152) and turn it into a gadget you can talk to Muse with.
Compared with the official web flasher, this build adds **Japanese reply captions** (`CONFIG_MUSE_CJK_FONT`),
and it **starts muted** (`CONFIG_MUSE_DEFAULT_VOLUME=0`; replies show only as captions until you turn the sound on).
To make sound, turn it on with the yellow button or Settings > Sound on the device (the setting is saved on the device).

## What you need

- ESP-IDF **v6.0.3** (at `~/.espressif/esp-idf-v6.0.3`; the SDK only supports this version)
- An SDK token: issue one at <https://gadgets.muse.ai/settings/sdk-tokens> (`mgst_…`, shown only once)
- The Muse app on your phone (same account as the token)
- 2.4GHz Wi-Fi
- A USB cable that carries data

## Steps

```bash
./muse.sh build      # build (the first time takes a while)
./muse.sh flash      # flash (StopWatch's port is detected automatically)
./muse.sh token      # write the SDK token (paste it; it isn't echoed)
./muse.sh monitor    # boot log (exit with Ctrl+])
```

Then pair from the phone:

1. Muse app → Settings → Devices → turn on **Developer mode**
2. Add Device → choose `MuseGadget-M5SW-XXXXXX`
3. Press the button on the device to confirm → set up 2.4GHz Wi-Fi

## Controls (USB port facing down)

| Button | Action |
|---|---|
| Yellow (top left) | Hold to talk, release to send / pairing confirmation |
| Blue (top right) | Speaker on/off; double press sends a photo (Grove camera) |
| Red (bottom left) | Power |

### Spoken replies (experimental)

With the speaker on (blue) and the volume up, replies are read out in Muse's own voice
(`CONFIG_MUSE_SPEAK_REPLIES`). The StopWatch sends each reply's text to Muse's Gadget API,
`POST /api/gadget/voice/speak`, and plays the MP3 that comes back, with the captions following;
speech starts about 2 s after the text. With the speaker off, or if Muse refuses, replies show
only as captions. Only the first 1,023 bytes of a reply are read (about 340 Japanese characters).

Tested on 2026-12-20. The route is documented only in an unmerged SDK pull request
([#879](https://github.com/meta/muse-gadget-sdk/pull/879)), so it may change. To check it without
sound, type `>speak.test TEXT` on the serial console: it logs the HTTP status and the size.
The patch also has the official StopWatch speaker fix (GPIO14, SDK commit `dc8b276`), without
which the speaker can whine instead of playing.

### Tumble (turn it over)

Turn the StopWatch over (Muse clings on right away), then back to viewing (within 40 degrees
of upright, or lying face up). It reads the BMI270 accelerometer:

- **Upside down or screen face down**: Muse clings to the ceiling upside down,
  drops onto its head, topples onto its back, then turns its face aside, puts
  a hand on the floor and pushes itself back up (about 4 s, after Muse Charm).
- **Tipped 60 degrees or more onto a side**: Muse lies against the wall on that
  side, slides down it onto the floor, and gets up the same way.

From the serial console: `>tumble` prints the state, `>tumble.go`,
`>tumble.right` and `>tumble.left` play one.

The face-aside and hand-on-the-floor pose is drawn by the avatar itself
(`muse_pose_t`'s `look`, `reach` and `tilt`). The avatar itself
(`muse_pixel.c`) is not in this repository; any avatar still tumbles, but
without that pose unless it handles those fields.

This is an addition to the SDK, kept in `tumble.patch`. After a fresh clone of the SDK:

```bash
git -C muse-gadget-sdk apply ../tumble.patch
```

### Photos (Unit CamS3-5MP on the Grove port)

**Double-press blue** to send just a photo: the StopWatch takes one (with a
shutter click when the speaker is on), shows it on the screen until Muse's
reply comes in (then the reply's caption takes over) and sends it to Muse
with the message "この写真を説明して" (describe this photo). It goes up the
voice-note path but with no audio item, so nothing is transcribed in place of
the message. The rim icons, the yellow talk icon (drawn as ♫) included, are
hidden. The first photo
after a while takes about 6 s (the camera boots); the next ones take under 1 s.

**Out of Muse's reach** (no Wi-Fi, or Muse doesn't answer), the photo is saved
in the StopWatch's flash instead and goes once Muse is back, the oldest first,
each with Muse's reply (`CONFIG_MUSE_PHOTO_QUEUE`). No SD card is needed: the
4 MB `files` partition holds 20 to 45 photos (85 to 190 KB each, more detail
takes more), and they survive a restart or a
flat battery. Full, it turns new photos away and keeps the old ones. A photo is
erased from the flash once Muse has it, or dropped after 8 failed tries with
Muse in reach. While one waits, Wi-Fi stays up for up to 30 minutes of sleep
(after that it goes when you wake the StopWatch). Unpairing or resetting
erases them all and restarts the StopWatch. They aren't encrypted in the flash.
To try it at your desk, `>photo.save` on the serial console saves one as if
offline, and it is sent right after.

Holding yellow sends a voice note only: with the Grove camera, photos go
only with the blue double press (the "Photo with voice notes" setting is
left out).

Live calls (`CONFIG_MUSE_REALTIME_VOICE`) are off in `sdkconfig.ja`: Muse's
VM answers `POST /voice/realtime` with HTTP 404 for this gadget, so the call
ends at once ("MUSE DIDN'T TAKE THE CALL"). Holding yellow records a voice note.

The CamS3-5MP's Grove wires are its USB D-/D+, so it needs its own firmware,
`cams3_grove/`, which turns them into a 2 Mbaud UART. The StopWatch powers it
from the Grove 5 V while photos are taken and turns it off after a minute idle.

| Wire | StopWatch | CamS3-5MP |
|---|---|---|
| Yellow | G10 (RX) | G20 (TX) |
| White | G11 (TX) | G19 (RX) |
| Red / Black | 5 V / GND | 5 V / GND |

Flashing the camera: connect it to the Mac with the Grove2USB-C adapter that
came with it, jumper G0 to GND on its header, plug it in (download mode), then:

```bash
cd cams3_grove && . ~/.espressif/esp-idf-v5.1.4/export.sh && idf.py -p /dev/cu.usbmodemXXXX flash
```

The camera firmware builds with ESP-IDF 5.1.4 and the esp32-camera copy from
M5's factory firmware (`cams3_grove/README.md`). G0 is read only at power-on,
so connect G0 to G (not EN) before plugging it in.

Remove the jumper, power it again, and put it back on the StopWatch's Grove
cable. `>gcam` on the StopWatch's serial console takes one test photo and
prints its size (`>gcam.dump` also prints the base64), `>photo` sends a
photo-only turn like the blue double press, and
`>gcam.cmd INFO|LOGS|PINS|CFG n` asks the camera directly (the StopWatch sends
`CFG 1`, VGA, because HD JPEGs are over the 192 KB limit). To go back to the factory firmware, use M5Burner
("UnitCamS3 5MP").

When you set up Japanese, try asking: "Reply with just one word in Japanese: 'hello'."

## Files

| Path | Contents |
|---|---|
| `muse-gadget-sdk/` | Official SDK (git clone; `tumble.patch` applied) |
| `sdkconfig.ja` | Additional settings (Japanese captions, muted, tumble, Grove camera, saved photos, spoken replies) |
| `tumble.patch` | The SDK additions (tumble, touch look, Grove camera, saved photos, spoken replies) |
| `cams3_grove/` | Unit CamS3-5MP firmware: photos over the Grove cable |
| `muse.sh` | build / flash / token / monitor |
| `set_token.py` | Sends the token over serial, same as the official web flasher |
| `m5stack-stopwatch-muse-guide/` | Japanese reference guide (Windows version) |

To go back to the stopwatch firmware: `../260906stopwatch/factory-backup/factory-16MB.bin`
(the factory image) or `pio run -t upload` in `260906stopwatch`.

## References

- [Muse Gadget SDK](https://github.com/facebookincubator/muse-gadget-sdk) / [Web Flasher](https://facebookincubator.github.io/muse-gadget-sdk/)
- [Japanese guide (Windows)](https://github.com/Tori41257/m5stack-stopwatch-muse-guide)
- [Talking to Muse with the StopWatch (note)](https://note.com/mauekusa/n/ne8a1ee1ac1a6)
- [classmethod: testing voice calls](https://dev.classmethod.jp/articles/shuntaka-muse-gadget-sdk-m5stack-stopwatch-voice/)
