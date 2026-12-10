/* Unison file synchronizer: src/blake3_c.h
 * Internal C interface to the self-contained BLAKE3 hasher (ADR-0006),
 * shared between blake3_stubs.c and copy_stubs.c.
 */

#ifndef UNISON_BLAKE3_C_H
#define UNISON_BLAKE3_C_H

#include <stddef.h>
#include <stdint.h>

#define UNISON_B3_OUT_LEN    32
#define UNISON_B3_BLOCK_LEN  64
#define UNISON_B3_CHUNK_LEN  1024
#define UNISON_B3_MAX_DEPTH  54

typedef struct {
    uint32_t cv[8];
    uint64_t chunk_counter;
    uint8_t  buf[UNISON_B3_BLOCK_LEN];
    uint8_t  buf_len;
    uint8_t  blocks_compressed;
} unison_b3_chunk_state;

typedef struct {
    unison_b3_chunk_state chunk;
    uint32_t              cv_stack[UNISON_B3_MAX_DEPTH][8];
    uint8_t               cv_stack_len;
} unison_b3_hasher;

void unison_b3_hasher_init(unison_b3_hasher *h);
void unison_b3_hasher_update(unison_b3_hasher *h, const uint8_t *input, size_t len);
void unison_b3_hasher_finalize(const unison_b3_hasher *h, uint8_t out[UNISON_B3_OUT_LEN]);

#endif /* UNISON_BLAKE3_C_H */
