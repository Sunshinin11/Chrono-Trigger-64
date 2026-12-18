#include "psx_lz16.h"

static inline uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/*
 * Lifted from SLUS_013.63 @ 0x80047044 (identical algorithm in KOK @ 0x8010361C):
 * - First u32 (LE) = unpacked byte size.
 * - Stream consists of 16-bit control words; each bit (LSB -> MSB) governs one 16-bit unit:
 *     bit == 1: literal 16-bit halfword copied to output
 *     bit == 0: backref halfword v:
 *               dist_bytes   = (v >> 5) * 2
 *               length_bytes = ((v & 31) + 2) * 2
 */
uint32_t psx_lz16_decompress(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap) {
    if (!src || !dst || src_len < 4) return 0;

    uint32_t out_size = read_le32(src);
    if (out_size == 0 || out_size > dst_cap) return 0;

    size_t in_pos = 4;
    uint32_t out_pos = 0;

    while (out_pos < out_size && in_pos + 2 <= src_len) {
        uint16_t ctrl = read_le16(src + in_pos);
        in_pos += 2;

        for (int bit = 0; bit < 16; bit++) {
            if (out_pos >= out_size || in_pos + 2 > src_len) break;

            uint16_t val = read_le16(src + in_pos);
            in_pos += 2;

            if (ctrl & (1u << bit)) {
                dst[out_pos++] = (uint8_t)(val & 0xFF);
                if (out_pos < out_size) {
                    dst[out_pos++] = (uint8_t)(val >> 8);
                }
            } else {
                uint32_t dist = (uint32_t)(val >> 5) * 2u;
                uint32_t len  = (uint32_t)((val & 31u) + 2u) * 2u;
                for (uint32_t k = 0; k < len && out_pos < out_size; k++) {
                    uint8_t b = (dist > 0 && dist <= out_pos) ? dst[out_pos - dist] : 0;
                    dst[out_pos++] = b;
                }
            }
        }
    }

    return out_pos;
}

uint32_t psx_fnv1a32(const uint8_t *data, size_t len) {
    uint32_t h = 0x811C9DC5u;
    for (size_t i = 0; i < len; i++) {
        h ^= data[i];
        h *= 0x01000193u;
    }
    return h;
}
