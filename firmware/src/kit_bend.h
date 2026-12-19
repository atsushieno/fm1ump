/* SPDX-License-Identifier: GPL-3.0-only */
/* Bends from the panel, as a MIDI 2.0 device sends them: three knobs bend single notes (Per-Note Pitch Bend), one
 * the whole channel (Pitch Bend). Include it after kit_midi.h.
 *
 * The last BEND_NOTES keys pressed are kept in a ring: a new note goes to the head, the head moves on, so knob n+1
 * belongs to slot n (from silence: the first key is KNOB 1's, the second KNOB 2's, the third KNOB 3's, the fourth
 * takes KNOB 1 over). Each slot has a one-byte bend, 0x80 = none, sent as the top byte of the 32-bit value
 * (0x80 -> 0x80000000, the exact center). A new note starts at 0x80; a note let go leaves its slot, its knob then does
 * nothing; with no key held at all the head is back at 0 and all values at 0x80. KNOB 4's bend stays where it is left.
 *
 * A receiver keeps a per-note bend for the note NUMBER, also after its note off (M2-104-UM): a note that was left bent
 * gets the center sent just before its next note on, not at its note off, where it would bend the release.
 *
 * Define before the #include (optional):
 *   NOTE_BEND(note, q12)       your own synth: bend this sounding note, 1/4096 semitone (+-NOTE_BEND_RANGE semitones)
 *   NOTE_BEND_RANGE            default 48, the MIDI 2.0 default sensitivity of Per-Note Pitch Bend
 *   PITCH_STEP                 KNOB 4: steps of the byte per detent, default 4 (32 detents to the end)
 * Then:
 *   bend_key_note(on, note, vel)   in place of key_note() for the panel's keys
 *   bend_knob(slot, detents)       KNOB 1..3 (slot 0..2): sends if the slot has a note
 *   pitch_knob(detents)            KNOB 4: sends, and bends your synth through midi_bend (kit_midi.h)
 *   bend_reset()                   no key is held any more (you silenced the panel yourself) */
#pragma once

#define BEND_NOTES 3u
#define BEND_CENTER 0x80u
#define BEND_FREE 0xFFu                         /* a slot without a note */
#ifndef NOTE_BEND_RANGE
#define NOTE_BEND_RANGE 48
#endif
#ifndef PITCH_STEP
#define PITCH_STEP 4
#endif

static struct {
    uint8_t note[BEND_NOTES], val[BEND_NOTES], head, pitch;
    uint32_t held[4];                           /* the keys held: bit n */
    uint32_t bent[4];                           /* notes the receiver has off center: bit n */
} kb = {{BEND_FREE, BEND_FREE, BEND_FREE}, {BEND_CENTER, BEND_CENTER, BEND_CENTER}, 0, BEND_CENTER, {0}, {0}};

static void bend_reset(void)
{
    uint32_t i;
    for (i = 0; i < BEND_NOTES; i++) { kb.note[i] = BEND_FREE; kb.val[i] = BEND_CENTER; }
    for (i = 0; i < 4u; i++) kb.held[i] = 0;
    kb.head = 0;
}

static void bend_key_note(uint32_t on, uint32_t note, uint32_t vel)
{
    uint32_t i, w, bit;
    note &= 127u;
    w = note >> 5; bit = 1u << (note & 31u);
    for (i = 0; i < BEND_NOTES; i++)            /* let go, or struck again (it moves to the head) */
        if (kb.note[i] == note) kb.note[i] = BEND_FREE;
    if (on) {
        if (kb.bent[w] & bit) {                 /* left bent last time: it starts in tune */
            kb.bent[w] &= ~bit;
            midi_send_note_bend(midi_out_ch(), note, BEND_CENTER << 24);
        }
        kb.held[w] |= bit;
        kb.note[kb.head] = (uint8_t)note;
        kb.val[kb.head] = BEND_CENTER;
        kb.head = (uint8_t)((kb.head + 1u) % BEND_NOTES);
    } else {
        kb.held[w] &= ~bit;
        if (!(kb.held[0] | kb.held[1] | kb.held[2] | kb.held[3])) bend_reset();
    }
    key_note(on, note, vel);
}

static uint32_t bend_turn(uint32_t v, int32_t d)   /* 0..0xFF; a turn across the center stops on it */
{
    int32_t n = (int32_t)v + d, c = (int32_t)BEND_CENTER;
    if (((int32_t)v < c && n > c) || ((int32_t)v > c && n < c)) n = c;
    return (uint32_t)(n < 0 ? 0 : n > 0xFF ? 0xFF : n);
}

static void bend_knob(uint32_t slot, int32_t detents)
{
    uint32_t note, v;
    if (slot >= BEND_NOTES || (note = kb.note[slot]) == BEND_FREE) return;
    if ((v = bend_turn(kb.val[slot], detents)) == kb.val[slot]) return;
    kb.val[slot] = (uint8_t)v;
    if (v == BEND_CENTER) kb.bent[note >> 5] &= ~(1u << (note & 31u));
    else kb.bent[note >> 5] |= 1u << (note & 31u);
    midi_send_note_bend(midi_out_ch(), note, v << 24);
#ifdef NOTE_BEND
    NOTE_BEND(note, ((int32_t)v - (int32_t)BEND_CENTER) * (NOTE_BEND_RANGE * 4096 / 128));
#endif
}

static void pitch_knob(int32_t detents)
{
    uint32_t v = bend_turn(kb.pitch, detents * PITCH_STEP);
    if (v == kb.pitch) return;
    kb.pitch = (uint8_t)v;
    midi_send_bend(midi_out_ch(), v << 24);
    midi_bend = ((int32_t)v - (int32_t)BEND_CENTER) * 64;   /* (14 bits, as it comes in) */
}
