/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of firmware/src/kit_bend.h: which knob bends which note, what is sent and when it resets.
 *   cc -Ifirmware/src -o bend_test tests/bend_test.c && ./bend_test */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static char out[1024];                       /* what was sent since the last expect() */
static void midi_send(uint32_t st, uint32_t d1, uint32_t d2) { (void)d2; sprintf(out + strlen(out), "%02X:%u ", st, d1); }
static void midi_send_bend(uint32_t ch, uint32_t v) { sprintf(out + strlen(out), "%02X=%08X ", 0xE0u | ch, v); }
static void midi_send_note_bend(uint32_t ch, uint32_t n, uint32_t v) { sprintf(out + strlen(out), "%02X:%u=%08X ", 0x60u | ch, n, v); }
static int midi_get(uint8_t *st, uint8_t *d1, uint8_t *d2) { (void)st; (void)d1; (void)d2; return 0; }
#define MIDI_NOTE(on, note, vel) ((void)(on), (void)(note), (void)(vel))
#include "kit_midi.h"
static int32_t synth_q12;
#define NOTE_BEND(note, q12) (synth_q12 = (q12))
#include "kit_bend.h"

static int bad;
static void expect(const char *what, const char *want)
{
    int ok = !strcmp(out, want);
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) printf("     want %s\n     got  %s\n", want, out);
    bad += !ok;
    out[0] = 0;
}
static void on(uint32_t n) { bend_key_note(1, n, 100); }
static void off(uint32_t n) { bend_key_note(0, n, 0); }

int main(void)
{
    bend_knob(0, 5);
    expect("no note: the knobs send nothing", "");
    on(60); on(64); on(67);
    expect("three notes: no bend with them", "90:60 90:64 90:67 ");
    bend_knob(0, 1); bend_knob(1, -1); bend_knob(2, 2);
    expect("KNOB 1-3 bend the 1st, 2nd, 3rd note, the byte << 24", "60:60=81000000 60:64=7F000000 60:67=82000000 ");
    on(71);
    bend_knob(0, 1);
    expect("a 4th note takes the oldest's knob, from the center", "90:71 60:71=81000000 ");
    off(64); bend_knob(1, 1);
    expect("a note let go: its knob does nothing", "80:64 ");
    on(64); bend_knob(1, 3);
    expect("struck again: centered first, then the note on, at the head", "60:64=80000000 90:64 60:64=83000000 ");
    off(67); off(71); off(64);
    expect("three let go, one (60, no knob) still held", "80:67 80:71 80:64 ");
    if (kb.head != 2u) { printf("FAIL the head stays while a key is held\n"); bad++; }
    off(60);
    expect("the last one let go", "80:60 ");
    if (kb.head || kb.val[0] != 0x80 || kb.val[1] != 0x80 || kb.val[2] != 0x80) { printf("FAIL no key held: head and values reset\n"); bad++; }
    on(62); bend_knob(0, 1); off(62);
    expect("after silence the first note is KNOB 1's again", "90:62 60:62=81000000 80:62 ");
    on(62); off(62); on(62);
    expect("a note left bent is centered once", "60:62=80000000 90:62 80:62 90:62 ");
    bend_knob(0, 500); bend_knob(0, 1);
    expect("the top is 0xFF, then nothing more", "60:62=FF000000 ");
    bend_knob(0, -300);
    expect("a turn across the center stops on it", "60:62=80000000 ");
    bend_knob(0, -300);
    expect("the bottom is 0", "60:62=00000000 ");
    if (synth_q12 != -48 * 4096) { printf("FAIL the synth: -48 semitones at 0 (%d)\n", synth_q12); bad++; }
    off(62); out[0] = 0;
    on(62); on(62); bend_knob(0, 1); bend_knob(1, 1);
    expect("the same note struck twice has one knob", "60:62=80000000 90:62 90:62 60:62=81000000 ");
    off(62); out[0] = 0;
    pitch_knob(1);
    expect("KNOB 4: pitch bend, with no note too", "E0=84000000 ");
    if (midi_bend != 256) { printf("FAIL the synth's bend %d\n", midi_bend); bad++; }
    midi_ch = 5;
    pitch_knob(-1); on(61); bend_knob(0, 1); off(61);
    expect("on the MIDI channel", "E4=80000000 94:61 64:61=81000000 84:61 ");
    printf(bad ? "%d FAILED\n" : "all passed\n", bad);
    return bad != 0;
}
