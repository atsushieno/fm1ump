/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of usb.c's descriptors (only get_desc runs: nothing here touches a register). Built twice, with
 * -DFELUCCA_UMP=1 and =0, each with -DFELUCCA_UAC=0 or 1; `dump` writes the device and configuration descriptors a
 * host would read, so tests/run_tests.sh can compare: the UMP build with usb_ump_on = 0 (the USB rescue) gives the
 * bytes of a build without FELUCCA_UMP.
 *   usb_desc_test check        the descriptors walk, lengths add up, alt 1 is where USB MIDI 2.0 wants it
 *   usb_desc_test dump [m1]    hex of device + configuration (m1: usb_ump_on = 0) */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FELUCCA_OTA 1
#define FELUCCA_CDC 0
#define HALF_FRAMES 256u
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
static void fm1_delay_ms(uint32_t ms) { (void)ms; }
static uint32_t ota_now_ms(void) { return 0; }
static void ota_idle(void) {}
#include "usb.c"

static int bad;
static void check(const char *what, int ok)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    bad += !ok;
}

static void dump(void)
{
    const uint8_t *d;
    uint16_t l, i;
    get_desc(0x0100, &d, &l);
    for (i = 0; i < l; i++)
        printf("%02X", d[i]);
    printf("\n");
    get_desc(0x0200, &d, &l);
    for (i = 0; i < l; i++)
        printf("%02X", d[i]);
    printf("\n");
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "dump")) {
#if FELUCCA_UMP
        usb_ump_on = !(argc > 2 && !strcmp(argv[2], "m1"));
#endif
        dump();
        return 0;
    }
#if !FELUCCA_UMP
    printf("(built without FELUCCA_UMP: nothing to check)\n");
    return 0;
#else
    const uint8_t *d, *dv;
    uint16_t l, lv, i;
    for (int on = 1; on >= 0; on--) {
        uint32_t sum = 0, alt1 = 0, alt1_at = 0, alt0_at = 0, eps_after = 0, cur_if = 0xFF, cur_alt = 0, nint = 0;
        usb_ump_on = (uint8_t)on;
        get_desc(0x0100, &dv, &lv);
        get_desc(0x0200, &d, &l);
        for (i = 0; i < l && d[i]; i += d[i]) {
            sum += d[i];
            if (d[i + 1] == 4u) {
                cur_if = d[i + 2];
                cur_alt = d[i + 3];
                nint += cur_alt == 0;
                if (cur_if == 1u && cur_alt == 0u)
                    alt0_at = i;
                if (cur_if == 1u && cur_alt == 1u) {
                    alt1++;
                    alt1_at = i;
                    if (d[i + 4] != 2u || d[i + 5] != 1u || d[i + 6] != 3u)
                        alt1 = 99;
                }
            }
            if (cur_if == 1u && cur_alt == 1u && d[i + 1] == 0x24u && d[i + 2] == 1u)
                eps_after |= (d[i + 3] == 0x00 && d[i + 4] == 0x02 && d[i + 5] == 7u) ? 1u : 0x100u;   /* bcdMSC 2.0 */
            if (cur_if == 1u && cur_alt == 1u && d[i + 1] == 5u)
                eps_after |= d[i] == 7u ? (d[i + 2] == 0x01u ? 2u : d[i + 2] == 0x81u ? 4u : 0x100u) : 0x100u;
            if (cur_if == 1u && cur_alt == 1u && d[i + 1] == 0x25u)
                eps_after |= d[i + 2] == 0x02u && d[i + 3] == 1u && d[i + 4] == 1u ? 8u : 0x100u;
        }
        printf("-- usb_ump_on = %d: configuration %u bytes, device bcdDevice %X.%02X\n", on, l, dv[13], dv[12]);
        check("the descriptors walk to the end and add up to wTotalLength", i == l && sum == l && (d[2] | d[3] << 8) == l);
        check("bNumInterfaces counts the interfaces (alt settings not)", d[4] == nint);
        if (on) {
            check("IF1 alt 1 once: MIDIStreaming, 2 endpoints", alt1 == 1);
            check("alt 1 right after alt 0's block (the MIDIStreaming settings together)", alt1_at > alt0_at &&
                  alt1_at == alt0_at + 74u);
            check("alt 1: MS header 2.0 (wTotalLength 7), EP1 OUT + IN bulk 64, MS general 2.0 -> block 1",
                  eps_after == 15u);
            check("bcdDevice + 0.04 with UMP", (dv[12] & 0x0Fu) == 4u);
            check("the configuration is CFG_LEN", l == CFG_LEN);
        } else {
            check("the rescue's view: no alt 1", alt1 == 0);
            check("the rescue's view: bcdDevice as without UMP", (dv[12] & 0x0Fu) == 0u);
        }
    }
    printf(bad ? "%d FAILED\n" : "all passed\n", bad);
    return bad != 0;
#endif
}
