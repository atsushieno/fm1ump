/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of firmware/src/usb_ump.h (USB-MIDI 2.0, alt 1): UMP in -> the USB-MIDI 1.0 packets and SysEx bytes
 * usb.c takes; USB-MIDI 1.0 packets out -> UMP; the answers to the host's endpoint and function block discovery.
 *   cc -Ifirmware/src -o ump_test tests/ump_test.c && ./ump_test */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t m1[64], m1n;                 /* what usb.c would get */
static uint8_t sx[256];
static uint32_t sxn;
#define UMP_M1_IN(p) (m1[m1n++ % 64u] = (p))
static uint32_t m2[8], m2n;                  /* the MIDI 2.0 messages handed on as they are */
#define UMP_M2_IN(msg, value) (m2[m2n++ % 8u] = (msg), m2[m2n++ % 8u] = (value))
#define UMP_SYSEX_IN(b) (sx[sxn++ % 256u] = (uint8_t)(b))
#define UMP_NAME "DINGHY TEST NAME 2"        /* 18 bytes: two UMPs for each name */
#include "usb_ump.h"

static int bad;
static void check(const char *what, int ok)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    bad += !ok;
}
static void clear(void)
{
    m1n = m2n = sxn = 0;
    ump_reset();
    ump_sq_r = ump_sq_w = 0;
}
static void in(const uint32_t *w, uint32_t n)
{
    while (n--)
        ump_rx_word(*w++);
}
static uint32_t sq(uint32_t *w)              /* the stream answers queued, words */
{
    uint32_t n = 0;
    while (ump_sq_r != ump_sq_w)
        w[n++] = ump_sq[ump_sq_r++ % UMP_SQ];
    return n;
}
/* USB-MIDI 1.0 SysEx packets for F0 .. F7, as usb.c ota_wire_send makes them */
static uint32_t m1_sysex(const uint8_t *p, uint32_t n, uint32_t *out)
{
    uint32_t i = 0, k = 0;
    while (i < n) {
        uint32_t c = n - i >= 3u ? 3u : n - i;
        uint32_t cin = c == 3u && i + 3u < n ? 4u : c == 3u ? 7u : 4u + c;
        out[k++] = cin | (uint32_t)p[i] << 8 | (c > 1u ? (uint32_t)p[i + 1] << 16 : 0u) |
                   (c > 2u ? (uint32_t)p[i + 2] << 24 : 0u);
        i += c;
    }
    return k;
}
/* out through ump_from_m1, then back in through ump_rx_word: the SysEx bytes again */
static int sysex_round(uint32_t len, uint32_t *umps)
{
    uint8_t msg[200];
    uint32_t p[80], w[400], np, nw = 0, i;
    msg[0] = 0xF0;
    for (i = 1; i + 1 < len; i++)
        msg[i] = (uint8_t)(i * 37u & 0x7Fu);
    msg[len - 1] = 0xF7;
    clear();
    np = m1_sysex(msg, len, p);
    for (i = 0; i < np; i++) {
        uint32_t k = ump_from_m1(p[i], w + nw);
        if (k > ump_m1_words(p[i]))
            return 0;
        nw += k;
    }
    *umps = nw / 2u;
    in(w, nw);
    return sxn == len && !memcmp(sx, msg, len);
}

int main(void)
{
    uint32_t w[64], n, i;

    /* ---- in: UMP -> USB-MIDI 1.0 ---- */
    clear();
    w[0] = 0x20913C64u;                       /* MT 2, group 1, note on ch 2, 60, 100 */
    in(w, 1);
    check("MT 2 note on -> USB-MIDI 1.0 packet (cable 0)", m1n == 1 && m1[0] == (0x9u | 0x91u << 8 | 60u << 16 | 100u << 24));
    clear();
    w[0] = 0x10F80000u;
    w[1] = 0x10FA0000u;
    w[2] = 0x10F20102u;
    in(w, 3);
    check("MT 1 clock, start, song position", m1n == 3 && m1[0] == (0xFu | 0xF8u << 8) && m1[1] == (0xFu | 0xFAu << 8) &&
                                                  m1[2] == (3u | 0xF2u << 8 | 1u << 16 | 2u << 24));
    clear();
    w[0] = 0x00000000u;                       /* NOOP */
    w[1] = 0x00201234u;                       /* JR timestamp */
    in(w, 2);
    check("utility messages: nothing", m1n == 0 && ump.rn == 0);

    clear();                                  /* SysEx F0 22 24 35 7D F7 (the soft key) in one complete UMP */
    w[0] = 0x30042224u;
    w[1] = 0x357D0000u;
    in(w, 2);
    check("SysEx7 complete -> F0 22 24 35 7D F7",
          sxn == 6 && !memcmp(sx, "\xF0\x22\x24\x35\x7D\xF7", 6));
    clear();                                  /* start (6), a note between, end (2) */
    w[0] = 0x30160102u;
    w[1] = 0x03040506u;
    w[2] = 0x20903C40u;
    w[3] = 0x30320708u;
    w[4] = 0x00000000u;
    in(w, 5);
    check("SysEx7 start + end, a note between: one SysEx, the note too",
          sxn == 10 && !memcmp(sx, "\xF0\x01\x02\x03\x04\x05\x06\x07\x08\xF7", 10) && m1n == 1);

    clear();                                  /* MT 4: velocity 16 bit -> 7, 0 -> 1 */
    w[0] = 0x40903C00u;
    w[1] = 0xFFFF0000u;
    w[2] = 0x40903D00u;
    w[3] = 0x00000000u;
    w[4] = 0x40803C00u;
    w[5] = 0x80000000u;
    in(w, 6);
    check("MT 4 note on 0xFFFF -> 127, 0 -> 1, note off 0x8000 -> 64",
          m1n == 3 && m1[0] >> 24 == 127u && m1[1] >> 24 == 1u && m1[2] >> 24 == 64u && (m1[2] & 0xFFFFu) == 0x8008u);
    clear();
    w[0] = 0x40E00000u;                       /* pitch bend centre */
    w[1] = 0x80000000u;
    w[2] = 0x40B10700u;                       /* CC 7 ch 2, max */
    w[3] = 0xFFFFFFFFu;
    in(w, 4);
    check("MT 4 pitch bend centre -> 0x2000, CC 7 max -> 127",
          m1n == 2 && m1[0] == (0xEu | 0xE0u << 8 | 0u << 16 | 0x40u << 24) && m1[1] == (0xBu | 0xB1u << 8 | 7u << 16 | 127u << 24));
    clear();
    w[0] = 0x40C00001u;                       /* program 5, bank 1 / 2 */
    w[1] = 0x05000102u;
    w[2] = 0x40200001u;                       /* RPN 0 / 1 */
    w[3] = 0x80000000u;
    in(w, 4);
    check("MT 4 program change with bank -> CC 0, CC 32, PC; RPN -> CC 101, 100, 6, 38",
          m1n == 7 && m1[0] == (0xBu | 0xB0u << 8 | 0u << 16 | 1u << 24) && m1[1] == (0xBu | 0xB0u << 8 | 32u << 16 | 2u << 24) &&
          m1[2] == (0xCu | 0xC0u << 8 | 5u << 16) && (m1[3] >> 16 & 0x7F) == 101u && (m1[4] >> 24) == 1u &&
          (m1[5] >> 16 & 0x7F) == 6u && (m1[5] >> 24) == 64u && (m1[6] >> 24) == 0u);
    clear();
    w[0] = 0x40003C00u;                       /* per-note controller: no MIDI 1.0 form */
    w[1] = 0x12345678u;
    in(w, 2);
    check("MT 4 per-note controller: dropped", m1n == 0 && m2n == 0);
    clear();
    w[0] = 0x43653C00u;                       /* per-note pitch bend, group 4, ch 6, note 60 */
    w[1] = 0x81234567u;
    in(w, 2);
    check("MT 4 per-note pitch bend: handed on with its 32 bits", m1n == 0 && m2n == 2 && m2[0] == 0x653C00u && m2[1] == 0x81234567u);
    clear();
    for (i = 0; i < 16u; i++)                 /* a 128-bit Flex Data, then a note: the note still arrives */
        w[i] = i == 0 ? 0xD0000000u : i < 4u ? 0x12345678u : 0;
    w[4] = 0x20903C40u;
    in(w, 5);
    check("an ignored 4-word message keeps the words in step", m1n == 1 && (m1[0] & 0xFFFFu) == 0x9009u);

    /* ---- stream discovery ---- */
    clear();
    w[0] = 0xF0000101u;                       /* Endpoint Discovery, UMP 1.1 */
    w[1] = 0x0000001Fu;                       /* everything */
    w[2] = w[3] = 0;
    in(w, 4);
    n = sq(w);
    check("Endpoint Discovery -> Info, Name (2 UMPs), Stream Config", n == 16);
    check("Endpoint Info: UMP 1.1, 1 static block, MIDI 2.0 only",
          w[0] == 0xF0010101u && w[1] == 0x81000200u && !w[2] && !w[3]);
    check("Endpoint Name: start 'DINGHY TEST NA', end 'ME 2'",
          w[4] == 0xF4034449u && w[5] == 0x4E474859u && w[8] == 0xFC034D45u && w[9] == 0x20320000u);
    check("Stream Configuration: MIDI 2.0, no JR", w[12] == 0xF0060200u);
    clear();
    w[0] = 0xF0050200u;                       /* Stream Configuration Request: MIDI 2.0, please */
    w[1] = w[2] = w[3] = 0;
    in(w, 4);
    n = sq(w);
    check("Stream Configuration Request (MIDI 2.0) -> notified: MIDI 2.0", n == 4 && w[0] == 0xF0060200u);
    clear();
    w[0] = 0xF0050100u;                       /* Stream Configuration Request: MIDI 1.0 (macOS asks for it) */
    in(w, 4);
    n = sq(w);
    check("Stream Configuration Request (MIDI 1.0) -> notified: MIDI 2.0", n == 4 && w[0] == 0xF0060200u);
    n = ump_from_m1(0x9u | 0x90u << 8 | 60u << 16 | 100u << 24, w);
    check("then a note on still goes out as MT 4", n == 2 && w[0] >> 28 == 4u);
    clear();
    w[0] = 0xF010FF03u;                       /* Function Block Discovery: all, info + name */
    w[1] = w[2] = w[3] = 0;
    in(w, 4);
    n = sq(w);
    check("Function Block Discovery -> Info + Name (2 UMPs)", n == 12);
    check("Function Block Info: active, block 0, both ways, group 1, one group",
          w[0] == 0xF0118033u && w[1] == 0x00010000u);
    check("Function Block Name: block 0, start, 13 bytes, then the rest",
          w[4] == 0xF4120044u && w[5] == 0x494E4748u && w[8] == 0xFC120041u && w[9] == 0x4D452032u && w[10] == 0);
    clear();
    w[0] = 0xF0100303u;                       /* block 3: we have none */
    in(w, 4);
    check("Function Block Discovery for a block we lack: no answer", sq(w) == 0);
    clear();
    for (i = 0; i < 20u; i++) {               /* a host that keeps asking: the queue stays bounded */
        w[0] = 0xF0000101u;
        w[1] = 0x1Fu;
        w[2] = w[3] = 0;
        in(w, 4);
    }
    check("repeated discovery: the answer queue never overflows", ump_sq_w - ump_sq_r <= UMP_SQ && ump.sq_full > 0);

    /* ---- out: USB-MIDI 1.0 -> UMP ---- */
    clear();
    n = ump_from_m1(0x9u | 0x90u << 8 | 60u << 16 | 100u << 24, w);
    check("note on 100 -> MT 4, group 1, velocity 0xC924 (min-center-max)",
          n == 2 && w[0] == 0x40903C00u && w[1] == 0xC9240000u);
    n = ump_from_m1(0x9u | 0x92u << 8 | 61u << 16 | 127u << 24, w);
    check("note on 127 -> velocity 0xFFFF", n == 2 && w[0] == 0x40923D00u && w[1] == 0xFFFF0000u);
    n = ump_from_m1(0x9u | 0x90u << 8 | 62u << 16 | 64u << 24, w);
    check("note on 64 -> velocity 0x8000 (the center stays the center)", n == 2 && w[1] == 0x80000000u);
    n = ump_from_m1(0x8u | 0x80u << 8 | 60u << 16, w);
    check("note off (key_note's 0x80, velocity 0) -> MT 4 note off, velocity 0",
          n == 2 && w[0] == 0x40803C00u && w[1] == 0);
    n = ump_from_m1(0x9u | 0x91u << 8 | 60u << 16, w);
    check("note on at velocity 0 -> MT 4 note off", n == 2 && w[0] == 0x40813C00u && w[1] == 0);
    n = ump_from_m1(0xBu | 0xB0u << 8 | 7u << 16 | 127u << 24, w);
    check("CC 7 127 -> MT 4 CC, 0xFFFFFFFF", n == 2 && w[0] == 0x40B00700u && w[1] == 0xFFFFFFFFu);
    n = ump_from_m1(0xBu | 0xB0u << 8 | 7u << 16, w);
    check("CC 7 0 -> 0", n == 2 && w[0] == 0x40B00700u && w[1] == 0);
    n = ump_from_m1(0xCu | 0xC3u << 8 | 9u << 16 | 0x55u << 24, w);
    check("program change -> MT 4, no bank, the program in w1", n == 2 && w[0] == 0x40C30000u && w[1] == 0x09000000u);
    n = ump_from_m1(0xEu | 0xE0u << 8 | 0x00u << 16 | 0x40u << 24, w);
    check("pitch bend centre 0x2000 -> 0x80000000", n == 2 && w[0] == 0x40E00000u && w[1] == 0x80000000u);
    n = ump_from_m1(0xEu | 0xE0u << 8 | 0x7Fu << 16 | 0x7Fu << 24, w);
    check("pitch bend top 0x3FFF -> 0xFFFFFFFF", n == 2 && w[1] == 0xFFFFFFFFu);
    n = ump_m2cv(0x603C00u, 0x81000000u, w);
    check("our own per-note pitch bend, note 60 -> MT 4 as it is", n == 2 && w[0] == 0x40603C00u && w[1] == 0x81000000u);
    n = ump_m2cv(0xE50000u, 0xFF000000u, w);
    check("our own pitch bend, ch 6 -> MT 4 as it is", n == 2 && w[0] == 0x40E50000u && w[1] == 0xFF000000u);
    n = ump_from_m1(0xDu | 0xD5u << 8 | 100u << 16, w);
    check("channel pressure 100 -> MT 4, 0xC9249249", n == 2 && w[0] == 0x40D50000u && w[1] == 0xC9249249u);
    n = ump_from_m1(0xFu | 0xF8u << 8, w);
    check("clock (midi_send(0xF8, 0, 0)) -> MT 1", n == 1 && w[0] == 0x10F80000u);
    n = ump_from_m1(0xFu | 0xF2u << 8 | 3u << 16 | 4u << 24, w);
    check("song position -> MT 1 with both bytes", n == 1 && w[0] == 0x10F20304u);
    n = ump_from_m1(0x5u | 0xF7u << 8, w);
    check("a lone F7 (ota_wire_send closing a cut frame) with no SysEx running: nothing", n == 0);

    check("SysEx of 1 byte between F0 / F7 (3 in all): one complete UMP", sysex_round(3, &n) && n == 1);
    check("SysEx of 6 data bytes: one complete UMP", sysex_round(8, &n) && n == 1);
    check("SysEx of 7 data bytes: start + end", sysex_round(9, &n) && n == 2);
    check("SysEx of 12 data bytes: start + end, six each", sysex_round(14, &n) && n == 2);
    check("SysEx of 13 data bytes: start + continue + end", sysex_round(15, &n) && n == 3);
    check("SysEx of 0 data bytes (F0 F7)", sysex_round(2, &n) && n == 1);
    check("a long SysEx (198 bytes, as the backup sends): the bytes come back the same", sysex_round(198, &n) && n == 33);
    clear();
    n = ump_from_m1(0x4u | 0xF0u << 8 | 0x7Du << 16 | 0x56u << 24, w);
    n += ump_from_m1(0x7u | 0x4Cu << 8 | 0x01u << 16 | 0xF7u << 24, w + n);
    check("VIBE LINK's F0 7D 56 4C 01 F7: one complete UMP, 4 bytes",
          n == 2 && w[0] == 0x30047D56u && w[1] == 0x4C010000u);

    check("Group Terminal Block descriptor: 18 bytes, one block, group 1, MIDI 2.0",
          sizeof UMP_GTB_DESC == 18 && UMP_GTB_DESC[3] == 18 && UMP_GTB_DESC[5] == 13 && UMP_GTB_DESC[10] == 0 &&
          UMP_GTB_DESC[11] == 1 && UMP_GTB_DESC[13] == 0x11);

    printf(bad ? "%d FAILED\n" : "all passed\n", bad);
    return bad != 0;
}
