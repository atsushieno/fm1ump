# FM-1 USB-MIDI 2.0 firmware (AI slop)

Firmware for the M-VAVE FM-1 that makes it a USB-MIDI 2.0 (UMP) device. It plays a simple sine synth, sends its keys
to the host as MIDI 2.0 messages, and receives MIDI too. Hosts without MIDI 2.0 support see a USB-MIDI 1.0 device.

It is based on [Dinghy](https://github.com/zvenson/dinghy) 0.6.1, modified since December 2026. Dinghy's own README is
kept as [README-original.md](README-original.md).

## Knobs

| Knob | Sends |
| --- | --- |
| KNOB 1, 2, 3 | Per-Note Pitch Bend for the last three notes you pressed and still hold, one knob each |
| KNOB 4 | Pitch Bend for the whole channel |

The built-in synth follows both, from the knobs and from the host: up to 48 semitones each way per note, 2 for the channel. Hosts on USB-MIDI 1.0 only get
KNOB 4, because MIDI 1.0 has no per-note bend. On the GLOBAL page (GLO) the knobs change settings instead.

## Build and install

Set up the toolchain and the SDK first: see "Set up once" in [README-original.md](README-original.md#2-set-up-once).
On macOS, Docker has to be running.

```sh
./build.sh
python3 tools/fm1_install.py build/dinghy.fwsc
```

Installing firmware is at your own risk. If it doesn't start, switch the FM-1 on and press **OCT-** within 2 seconds:
that opens the USB rescue, where you can install another build.

If macOS still shows the FM-1 as MIDI 1.0, remove it in Audio MIDI Setup (Window > Show MIDI Studio) and plug it in
again.

## License

GPL-3.0-only. Credits and third-party parts are in [LICENSING.md](LICENSING.md).
