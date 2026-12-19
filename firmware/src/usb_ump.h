/* SPDX-License-Identifier: GPL-3.0-only */
/* USB-MIDI 2.0 (UMP) for usb.c: the MIDIStreaming interface's alternate setting 1, beside the USB-MIDI 1.0 one (alt 0).
 * No hardware here, only the formats, so tests/ump_test.c runs it on a computer. usb.c keeps its 4-byte USB-MIDI 1.0
 * event packets everywhere (the rings, midi_get / midi_send, the SysEx frames of ota.c and the kit): with alt 1
 * selected, what arrives is turned into them and what leaves is turned into UMP, here.
 *
 *   in   ump_rx_word(w)          one UMP word from EP1 OUT (any packet size, a message may span USB packets); it hands
 *                                UMP_M2_IN(msg, value) a per-note pitch bend as it is (msg as ump_m2cv's),
 *                                UMP_M1_IN(pkt) USB-MIDI 1.0 event packets (cable 0) and UMP_SYSEX_IN(byte) SysEx bytes
 *                                (F0 .. F7) to the includer, and queues the answers to the host's stream discovery
 *   out  ump_from_m1(pkt, w)     one USB-MIDI 1.0 event packet -> 0..4 UMP words (SysEx is packed six bytes a packet,
 *                                so a byte may wait for the next packet); ump_m1_words(pkt) is the most it may write
 *        ump_m2cv(msg, v, w)     a MIDI 2.0 channel voice message as it is: status << 16 | note << 8 | index, its value
 *        ump_sq_*                the stream answers waiting for EP1 IN, whole messages, 4 words each
 *   ump_reset()                  a bus reset, a configuration, SET_INTERFACE: nothing half done carries over
 *
 * What the host sees (USB MIDI 2.0 class definition; M2-104-UM UMP and MIDI 2.0 protocol 1.1):
 *   one Group Terminal Block: group 1, both directions, MIDI 2.0 protocol (UMP_GTB_DESC, asked for with GET_DESCRIPTOR
 *   0x2601); one static Function Block over the same group, both ways, named UMP_NAME; the endpoint named UMP_NAME too.
 *   The FM-1 speaks the MIDI 2.0 protocol: channel voice goes out as MT 4 (the default translation from MIDI 1.0,
 *   M2-104-UM: values min-center-max upscaled, a note on at velocity 0 as a note off), system as MT 1, SysEx as MT 3.
 *   MT 4 coming in gets the default translation to MIDI 1.0 for the synth (as tusb_ump does it); MT 2 is taken too.
 *   The endpoint offers MIDI 2.0 only: offered both, macOS asked for MIDI 1.0 (2026-12), so a Stream Configuration
 *   Request for MIDI 1.0 is answered with MIDI 2.0, the host translating.
 *   Device Identity, Product Instance Id, JR timestamps, SysEx8, Flex Data: not offered, ignored when they come.
 *   All 16 groups are taken in, as cable 0 (the device listens on every group, as OMNI does on every channel).
 * The words are little-endian on the wire (byte 3 holds the message type), as USB MIDI 2.0 has them. */
#pragma once
#include <stdint.h>

#ifndef UMP_NAME
#define UMP_NAME "Felucca"
#endif
#define UMP_GROUP 0u                     /* the one group we send on (group 1 to a person) */

/* GET_DESCRIPTOR (interface), wValue 0x2601: the Group Terminal Block descriptors */
static const uint8_t UMP_GTB_DESC[18] = {
    5, 0x26, 0x01, 18, 0,                /* header: wTotalLength 18 */
    13, 0x26, 0x02, 1, 0x00,             /* block 1, bidirectional */
    UMP_GROUP, 1, 0,                     /* first group, one group, no string */
    0x11,                                /* MIDI 2.0 protocol */
    0, 0, 0, 0};                         /* bandwidth in, out: unknown */

/* words in a UMP by its message type */
static const uint8_t UMP_LEN[16] = {1, 1, 1, 2, 2, 4, 1, 1, 2, 2, 2, 3, 3, 4, 4, 4};

static struct {
    uint32_t rw[4];                      /* the message being received */
    uint8_t rn;
    uint8_t sx[6], sxn, sx_on, sx_open;  /* SysEx out: bytes waiting, a SysEx is running, its start was sent */
    uint32_t rx_msgs, rx_dropped, tx_msgs, stream_in, sq_full;
} ump;

#define UMP_SQ 64u                       /* stream answers: 16 messages */
static uint32_t ump_sq[UMP_SQ];
static uint32_t ump_sq_w, ump_sq_r;

static void ump_reset(void)
{
    ump.rn = 0;
    ump.sxn = 0;
    ump.sx_on = 0;
    ump.sx_open = 0;
    ump_sq_r = ump_sq_w;
}

static void ump_sq_put(uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3)
{
    if (UMP_SQ - (ump_sq_w - ump_sq_r) < 4u) {
        ump.sq_full++;
        return;
    }
    ump_sq[ump_sq_w++ % UMP_SQ] = w0;
    ump_sq[ump_sq_w++ % UMP_SQ] = w1;
    ump_sq[ump_sq_w++ % UMP_SQ] = w2;
    ump_sq[ump_sq_w++ % UMP_SQ] = w3;
}

/* ------------------------------------------------------------ stream messages (MT 0xF) --- */
static uint32_t ump_slen(const char *s)
{
    uint32_t n = 0;
    while (s[n])
        n++;
    return n;
}

/* a name as a run of stream messages: `lead` bytes go first (the Function Block's number), then the text, as many
 * UMPs as it takes (form 0 complete, 1 start, 2 continue, 3 end), unused bytes 0 */
static void ump_name_put(uint32_t status, int lead, uint32_t lead_byte, const char *s, uint32_t max)
{
    uint32_t n = ump_slen(s), per = 14u - (uint32_t)lead, pos = 0, i;
    if (n > max)
        n = max;
    do {
        uint8_t b[16] = {0};
        uint32_t form = n <= per ? 0u : pos == 0 ? 1u : pos + per >= n ? 3u : 2u;
        b[0] = (uint8_t)(0xF0u | form << 2 | status >> 8);
        b[1] = (uint8_t)status;
        i = 2;
        if (lead)
            b[i++] = (uint8_t)lead_byte;
        for (; i < 16u && pos < n; i++)
            b[i] = (uint8_t)s[pos++];
        ump_sq_put((uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3],
                   (uint32_t)b[4] << 24 | (uint32_t)b[5] << 16 | (uint32_t)b[6] << 8 | b[7],
                   (uint32_t)b[8] << 24 | (uint32_t)b[9] << 16 | (uint32_t)b[10] << 8 | b[11],
                   (uint32_t)b[12] << 24 | (uint32_t)b[13] << 16 | (uint32_t)b[14] << 8 | b[15]);
    } while (pos < n);
}

static void ump_stream_in(const uint32_t *w)
{
    uint32_t status = (w[0] >> 16) & 0x3FFu;
    ump.stream_in++;
    switch (status) {
    case 0x000: {                                       /* Endpoint Discovery: w1 says which answers */
        uint32_t filter = w[1] & 0xFFu;
        if (filter & 0x01u)                             /* Endpoint Info: UMP 1.1, one static block, MIDI 2.0 */
            ump_sq_put(0xF0010101u, 1u << 31 | 1u << 24 | 1u << 9, 0, 0);
        if (filter & 0x04u)                             /* Endpoint Name */
            ump_name_put(0x003u, 0, 0, UMP_NAME, 98u);
        if (filter & 0x10u)                             /* Stream Configuration: MIDI 2.0, no JR timestamps */
            ump_sq_put(0xF0060200u, 0, 0, 0);
        break;
    }
    case 0x005:                                         /* Stream Configuration Request: MIDI 2.0 is what we speak */
        ump_sq_put(0xF0060200u, 0, 0, 0);
        break;
    case 0x010: {                                       /* Function Block Discovery: block (0xFF all), filter */
        uint32_t blk = (w[0] >> 8) & 0xFFu, filter = w[0] & 0xFFu;
        if (blk != 0u && blk != 0xFFu)
            break;
        if (filter & 0x01u)                             /* Info: active, block 0, sender and receiver, both ways; */
            ump_sq_put(0xF0118033u, UMP_GROUP << 24 | 1u << 16, 0, 0);   /* group 1, one group, no MIDI-CI */
        if (filter & 0x02u)
            ump_name_put(0x012u, 1, 0, UMP_NAME, 91u);
        break;
    }
    default:                                            /* notifications, identity, clips: nothing to say */
        break;
    }
}

/* ------------------------------------------------------------------------- in: UMP -> USB-MIDI 1.0 --- */
/* MIDI 2.0 channel voice (MT 4) -> MIDI 1.0 (the default translation, M2-104-UM; the mapping as tusb_ump's
 * ump_midi2cv_to_usbmidi1): values to their top 7 / 14 bits, a note on at velocity 0 -> 1, a bank with a program
 * change as CC 0 / 32, RPN / NRPN as CC 101 / 100 or 99 / 98 + 6 / 38. Per-note messages have no MIDI 1.0 form:
 * the pitch bend goes on as it is, the others are dropped */
static void ump_m2cv_in(uint32_t w0, uint32_t w1)
{
    uint32_t op = (w0 >> 20) & 15u, ch = (w0 >> 16) & 15u, b1 = (w0 >> 8) & 0x7Fu, b2 = w0 & 0x7Fu;
    uint32_t hi7 = w1 >> 25, v14 = w1 >> 18;
#define UMP_CV(st, d1, d2) UMP_M1_IN(((st) >> 4) | (uint32_t)(st) << 8 | ((d1) & 0x7Fu) << 16 | ((d2) & 0x7Fu) << 24)
    switch (op) {
    case 0x9:
        UMP_CV(0x90u | ch, b1, hi7 ? hi7 : 1u);
        break;
    case 0x8:
        UMP_CV(0x80u | ch, b1, hi7);
        break;
    case 0xA:
        UMP_CV(0xA0u | ch, b1, hi7);
        break;
    case 0xB:
        UMP_CV(0xB0u | ch, b1, hi7);
        break;
    case 0xD:
        UMP_CV(0xD0u | ch, hi7, 0u);
        break;
    case 0x6:                                           /* per-note pitch bend */
        UMP_M2_IN((0x60u | ch) << 16 | b1 << 8, w1);
        break;
    case 0xE:
        UMP_CV(0xE0u | ch, v14 & 0x7Fu, v14 >> 7);
        break;
    case 0xC:
        if (w0 & 1u) {                                  /* bank valid */
            UMP_CV(0xB0u | ch, 0u, (w1 >> 8) & 0x7Fu);
            UMP_CV(0xB0u | ch, 32u, w1 & 0x7Fu);
        }
        UMP_CV(0xC0u | ch, (w1 >> 24) & 0x7Fu, 0u);
        break;
    case 0x2:                                           /* registered / assignable controller */
    case 0x3:
        UMP_CV(0xB0u | ch, op == 2u ? 101u : 99u, b1);
        UMP_CV(0xB0u | ch, op == 2u ? 100u : 98u, b2);
        UMP_CV(0xB0u | ch, 6u, v14 >> 7);
        UMP_CV(0xB0u | ch, 38u, v14 & 0x7Fu);
        break;
    default:
        ump.rx_dropped++;
        break;
    }
#undef UMP_CV
}

static void ump_msg_in(const uint32_t *w)
{
    uint32_t mt = w[0] >> 28, st = (w[0] >> 16) & 0xFFu, d1 = (w[0] >> 8) & 0xFFu, d2 = w[0] & 0xFFu;
    ump.rx_msgs++;
    switch (mt) {
    case 0x1:                                           /* system: realtime and common, as USB-MIDI 1.0 has them */
        if (st >= 0xF8u)
            UMP_M1_IN(0xFu | st << 8);
        else if (st == 0xF1u || st == 0xF3u)
            UMP_M1_IN(2u | st << 8 | (d1 & 0x7Fu) << 16);
        else if (st == 0xF2u)
            UMP_M1_IN(3u | st << 8 | (d1 & 0x7Fu) << 16 | (d2 & 0x7Fu) << 24);
        else if (st == 0xF6u)
            UMP_M1_IN(5u | st << 8);
        else
            ump.rx_dropped++;
        break;
    case 0x2:                                           /* MIDI 1.0 channel voice: the packet as it is (usb.c checks it) */
        if (st >= 0x80u && st < 0xF0u)
            UMP_M1_IN((st >> 4) | st << 8 | d1 << 16 | d2 << 24);
        else
            ump.rx_dropped++;
        break;
    case 0x3: {                                         /* SysEx7: 0 complete, 1 start, 2 continue, 3 end */
        uint32_t form = (w[0] >> 20) & 15u, n = (w[0] >> 16) & 15u, i;
        uint8_t b[6];
        if (form > 3u || n > 6u) {
            ump.rx_dropped++;
            break;
        }
        b[0] = (uint8_t)d1;
        b[1] = (uint8_t)d2;
        b[2] = (uint8_t)(w[1] >> 24);
        b[3] = (uint8_t)(w[1] >> 16);
        b[4] = (uint8_t)(w[1] >> 8);
        b[5] = (uint8_t)w[1];
        if (form <= 1u)
            UMP_SYSEX_IN(0xF0u);
        for (i = 0; i < n; i++)
            UMP_SYSEX_IN(b[i]);
        if (form == 0u || form == 3u)
            UMP_SYSEX_IN(0xF7u);
        break;
    }
    case 0x4:
        ump_m2cv_in(w[0], w[1]);
        break;
    case 0xF:
        ump_stream_in(w);
        break;
    default:                                            /* utility (NOOP, JR), SysEx8, Flex Data, reserved */
        if (mt)
            ump.rx_dropped++;
        break;
    }
}

static void ump_rx_word(uint32_t w)
{
    ump.rw[ump.rn++] = w;
    if (ump.rn >= UMP_LEN[ump.rw[0] >> 28]) {
        ump.rn = 0;
        ump_msg_in(ump.rw);
    }
}

/* the most events one EP1 OUT packet (64 bytes) can hand on: 8 RPNs in MT 4, 4 events each */
#define UMP_RX_EVENTS_MAX 32u

/* ------------------------------------------------------------------------ out: USB-MIDI 1.0 -> UMP --- */
static uint32_t ump_sx_emit(uint32_t form, uint32_t *w)  /* the waiting SysEx bytes as one SysEx7 UMP (2 words) */
{
    uint8_t *b = ump.sx;
    uint32_t n = ump.sxn, i;
    for (i = n; i < 6u; i++)
        b[i] = 0;
    w[0] = 0x3u << 28 | UMP_GROUP << 24 | form << 20 | n << 16 | (uint32_t)b[0] << 8 | b[1];
    w[1] = (uint32_t)b[2] << 24 | (uint32_t)b[3] << 16 | (uint32_t)b[4] << 8 | b[5];
    ump.sxn = 0;
    ump.tx_msgs++;
    return 2;
}

/* one SysEx byte: 0 or 2 words. Six bytes wait until the seventh (or F7) says whether more follow */
static uint32_t ump_sx_byte(uint8_t c, uint32_t *w)
{
    if (c == 0xF0u) {                                   /* a new SysEx: an unfinished one is dropped */
        ump.sx_on = 1;
        ump.sx_open = 0;
        ump.sxn = 0;
        return 0;
    }
    if (!ump.sx_on)
        return 0;                                       /* (a lone F7 closing nothing, a stray byte) */
    if (c == 0xF7u) {
        ump.sx_on = 0;
        return ump_sx_emit(ump.sx_open ? 3u : 0u, w);
    }
    if (c & 0x80u)
        return 0;
    if (ump.sxn == 6u) {
        uint32_t k = ump_sx_emit(ump.sx_open ? 2u : 1u, w);
        ump.sx_open = 1;
        ump.sx[ump.sxn++] = c;
        return k;
    }
    ump.sx[ump.sxn++] = c;
    return 0;
}

static int ump_m1_is_sysex(uint32_t pkt)
{
    uint32_t cin = pkt & 15u, b1 = (pkt >> 8) & 0xFFu;
    return (cin >= 4u && cin <= 7u && !(cin == 5u && b1 >= 0x80u && b1 != 0xF7u)) ||
           (cin == 0xFu && (b1 == 0xF0u || b1 == 0xF7u));
}

/* the most words ump_from_m1 writes for this packet */
static uint32_t ump_m1_words(uint32_t pkt) { return ump_m1_is_sysex(pkt) ? 4u : 2u; }

/* min-center-max upscaling (M2-104-UM, the default translation): 0 stays 0, the center stays the center (64 -> 0x8000),
 * the top reaches all ones; above the center the low bits repeat */
static uint32_t ump_up(uint32_t v, uint32_t bits, uint32_t to)
{
    uint32_t scale = to - bits, out = v << scale, rbits = bits - 1u, r;
    if (v <= 1u << rbits)
        return out;
    r = v & ((1u << rbits) - 1u);
    r = scale > rbits ? r << (scale - rbits) : r >> (rbits - scale);
    while (r) {
        out |= r;
        r >>= rbits;
    }
    return out;
}

/* MIDI 1.0 channel voice -> MIDI 2.0 (MT 4, two words). Our own CCs go as CCs: no bank or RPN sequences to merge */
static uint32_t ump_m2cv_out(uint32_t st, uint32_t d1, uint32_t d2, uint32_t *w)
{
    uint32_t op = st >> 4, ch = st & 15u;
    w[0] = 0x4u << 28 | UMP_GROUP << 24 | ch << 16;
    w[1] = 0;
    switch (op) {
    case 0x9:
        if (d2) {
            w[0] |= 0x9u << 20 | d1 << 8;
            w[1] = ump_up(d2, 7u, 16u) << 16;
            break;
        }
        /* fall through: a note on at velocity 0 is a note off */
    case 0x8:
        w[0] |= 0x8u << 20 | d1 << 8;
        w[1] = ump_up(d2, 7u, 16u) << 16;
        break;
    case 0xA:
    case 0xB:
        w[0] |= op << 20 | d1 << 8;
        w[1] = ump_up(d2, 7u, 32u);
        break;
    case 0xC:
        w[0] |= 0xCu << 20;
        w[1] = d1 << 24;
        break;
    case 0xD:
        w[0] |= 0xDu << 20;
        w[1] = ump_up(d1, 7u, 32u);
        break;
    default:                                            /* 0xE: pitch bend, 14 bits */
        w[0] |= 0xEu << 20;
        w[1] = ump_up(d1 | d2 << 7, 14u, 32u);
        break;
    }
    ump.tx_msgs++;
    return 2;
}

/* a MIDI 2.0 channel voice message of our own (MT 4), nothing translated: two words */
static uint32_t ump_m2cv(uint32_t msg, uint32_t value, uint32_t *w)
{
    w[0] = 0x4u << 28 | UMP_GROUP << 24 | (msg & 0xFFFFFFu);
    w[1] = value;
    ump.tx_msgs++;
    return 2;
}

/* one USB-MIDI 1.0 event packet (cable ignored: we have one group) -> UMP words, the number written */
static uint32_t ump_from_m1(uint32_t pkt, uint32_t *w)
{
    uint32_t cin = pkt & 15u, b1 = (pkt >> 8) & 0xFFu, b2 = (pkt >> 16) & 0x7Fu, b3 = (pkt >> 24) & 0x7Fu;
    uint32_t n = 0, k, i;
    if (ump_m1_is_sysex(pkt)) {
        k = cin == 4u || cin == 7u ? 3u : cin == 6u ? 2u : 1u;
        for (i = 0; i < k; i++)
            n += ump_sx_byte((uint8_t)(pkt >> (8u * (i + 1u))), w + n);
        return n;
    }
    if (cin >= 8u && cin <= 0xEu && b1 >= 0x80u && b1 < 0xF0u)
        return ump_m2cv_out(b1, b2, b3, w);
    if ((cin == 0xFu || cin == 2u || cin == 3u || cin == 5u) && b1 >= 0xF1u) {   /* system common, realtime */
        if (b1 == 0xF1u || b1 == 0xF3u)
            b3 = 0;
        else if (b1 != 0xF2u)
            b2 = b3 = 0;
        if (b1 == 0xF4u || b1 == 0xF5u || b1 == 0xF7u)
            return 0;
        w[0] = 0x1u << 28 | UMP_GROUP << 24 | b1 << 16 | b2 << 8 | b3;
        ump.tx_msgs++;
        return 1;
    }
    return 0;
}
