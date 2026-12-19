#ifndef PSX_LZ16_H
#define PSX_LZ16_H

#include <stdint.h>
#include <stddef.h>

/**
 * Static MIPS-to-C AOT translation of Chrono Trigger PSX LZ16 decompressor
 * (SLUS_013.63 @ 0x80047044 / KOK.BIN @ 0x8010361C).
 *
 * Reads little-endian 16-bit LZ16 stream from PSX overlay data and writes
 * the unpacked overlay bytes into big-endian N64 RAM.
 *
 * @param src Pointer to LZ16-compressed blob in N64 RAM
 * @param src_len Size of compressed input buffer
 * @param dst Destination buffer (must hold unpacked size)
 * @param dst_cap Capacity of destination buffer
 * @return Exact unpacked byte count, or 0 on error
 */
uint32_t psx_lz16_decompress(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap);

/**
 * Compute FNV-1a 32-bit hash for unpacked overlay verification.
 */
uint32_t psx_fnv1a32(const uint8_t *data, size_t len);

#endif
