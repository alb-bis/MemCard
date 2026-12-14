/* SPDX-License-Identifier: MPL-2.0 */
/* I break dell'utente: 6 slot nella zona dati, caricati via USB (companion di fm1-base, web/break.html).
 * File: "MCB1", u32 numero di campioni, poi IMA ADPCM mono 22050 Hz. L'intestazione si scrive per ultima: uno
 * scaricamento interrotto lascia lo slot vuoto. */
#define USLOTS 6u
#define USLOT_BASE 0x98000u
#define USLOT_BYTES 0x9000u                         /* 36 KB: circa 3,3 s */
#define USER_MAX ((USLOT_BYTES - 8u) * 2u)

static struct { uint8_t head[8]; uint32_t erased; } uw;
static uint32_t uslot(uint32_t i) { return USLOT_BASE + i * USLOT_BYTES; }
static uint32_t mc_rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static uint32_t user_len(uint32_t i)                /* campioni nello slot, 0 = vuoto */
{
    const uint8_t *p = plat_data(uslot(i));
    if (!p || mc_rd32(p) != 0x3142434Du) return 0;
    uint32_t n = mc_rd32(p + 4);
    return n >= 16u && n <= USER_MAX ? n : 0;
}

static uint32_t crc_add(uint32_t c, const uint8_t *p, uint32_t n)
{
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return c;
}
