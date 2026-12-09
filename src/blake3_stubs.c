/* Unison file synchronizer: src/blake3_stubs.c
 * Self-contained BLAKE3 v1.0 implementation + OCaml C stubs (ADR-0006).
 *
 * Follows the official BLAKE3 specification (256-bit output, 64-byte blocks,
 * 1024-byte chunks, binary Merkle tree CV stack). Zero external dependencies.
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include <caml/mlvalues.h>
#include <caml/memory.h>
#include <caml/alloc.h>
#include <caml/custom.h>
#include <caml/fail.h>

#define B3_OUT_LEN    32
#define B3_BLOCK_LEN  64
#define B3_CHUNK_LEN  1024
#define B3_MAX_DEPTH  54

#define B3_CHUNK_START (1u << 0)
#define B3_CHUNK_END   (1u << 1)
#define B3_PARENT      (1u << 2)
#define B3_ROOT        (1u << 3)

static const uint32_t B3_IV[8] = {
    0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
    0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u,
};

static const uint8_t B3_MSG_PERM[16] = {
    2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8
};

static inline uint32_t b3_rotr32(uint32_t x, unsigned int n) {
    return (x >> n) | (x << (32u - n));
}

static inline uint32_t b3_load32_le(const uint8_t *p) {
    return ((uint32_t)p[0])
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static inline void b3_store32_le(uint8_t *p, uint32_t w) {
    p[0] = (uint8_t)(w & 0xFFu);
    p[1] = (uint8_t)((w >> 8) & 0xFFu);
    p[2] = (uint8_t)((w >> 16) & 0xFFu);
    p[3] = (uint8_t)((w >> 24) & 0xFFu);
}

static inline void b3_g(uint32_t st[16], size_t a, size_t b, size_t c, size_t d,
                        uint32_t mx, uint32_t my) {
    st[a] = st[a] + st[b] + mx;
    st[d] = b3_rotr32(st[d] ^ st[a], 16);
    st[c] = st[c] + st[d];
    st[b] = b3_rotr32(st[b] ^ st[c], 12);
    st[a] = st[a] + st[b] + my;
    st[d] = b3_rotr32(st[d] ^ st[a], 8);
    st[c] = st[c] + st[d];
    st[b] = b3_rotr32(st[b] ^ st[c], 7);
}

static inline void b3_round(uint32_t st[16], const uint32_t m[16]) {
    b3_g(st, 0, 4, 8,  12, m[0],  m[1]);
    b3_g(st, 1, 5, 9,  13, m[2],  m[3]);
    b3_g(st, 2, 6, 10, 14, m[4],  m[5]);
    b3_g(st, 3, 7, 11, 15, m[6],  m[7]);
    b3_g(st, 0, 5, 10, 15, m[8],  m[9]);
    b3_g(st, 1, 6, 11, 12, m[10], m[11]);
    b3_g(st, 2, 7, 8,  13, m[12], m[13]);
    b3_g(st, 3, 4, 9,  14, m[14], m[15]);
}

static inline void b3_permute(uint32_t m[16]) {
    uint32_t tmp[16];
    for (size_t i = 0; i < 16; ++i) {
        tmp[i] = m[B3_MSG_PERM[i]];
    }
    memcpy(m, tmp, sizeof(tmp));
}

static void b3_compress(const uint32_t cv[8], const uint8_t block[B3_BLOCK_LEN],
                        uint64_t counter, uint32_t block_len, uint32_t flags,
                        uint32_t out[16]) {
    uint32_t m[16];
    for (size_t i = 0; i < 16; ++i) {
        m[i] = b3_load32_le(block + i * 4);
    }

    uint32_t st[16] = {
        cv[0], cv[1], cv[2], cv[3],
        cv[4], cv[5], cv[6], cv[7],
        B3_IV[0], B3_IV[1], B3_IV[2], B3_IV[3],
        (uint32_t)counter, (uint32_t)(counter >> 32),
        block_len, flags
    };

    for (int r = 0; r < 7; ++r) {
        b3_round(st, m);
        if (r < 6) {
            b3_permute(m);
        }
    }

    for (size_t i = 0; i < 8; ++i) {
        st[i] ^= st[i + 8];
        st[i + 8] ^= cv[i];
    }
    memcpy(out, st, sizeof(st));
}

typedef struct {
    uint32_t input_cv[8];
    uint8_t  block[B3_BLOCK_LEN];
    uint32_t block_len;
    uint64_t counter;
    uint32_t flags;
} b3_output;

static void b3_output_chaining_value(const b3_output *o, uint32_t cv[8]) {
    uint32_t words[16];
    b3_compress(o->input_cv, o->block, o->counter, o->block_len, o->flags, words);
    memcpy(cv, words, 8 * sizeof(uint32_t));
}

static void b3_output_root_bytes(const b3_output *o, uint8_t out[B3_OUT_LEN]) {
    uint32_t words[16];
    b3_compress(o->input_cv, o->block, 0, o->block_len, o->flags | B3_ROOT, words);
    for (size_t i = 0; i < 8; ++i) {
        b3_store32_le(out + i * 4, words[i]);
    }
}

typedef struct {
    uint32_t cv[8];
    uint64_t chunk_counter;
    uint8_t  buf[B3_BLOCK_LEN];
    uint8_t  buf_len;
    uint8_t  blocks_compressed;
} b3_chunk_state;

static void b3_chunk_init(b3_chunk_state *cs, uint64_t counter) {
    memcpy(cs->cv, B3_IV, sizeof(B3_IV));
    cs->chunk_counter = counter;
    memset(cs->buf, 0, B3_BLOCK_LEN);
    cs->buf_len = 0;
    cs->blocks_compressed = 0;
}

static inline size_t b3_chunk_len(const b3_chunk_state *cs) {
    return (size_t)B3_BLOCK_LEN * (size_t)cs->blocks_compressed + (size_t)cs->buf_len;
}

static inline uint32_t b3_chunk_start_flag(const b3_chunk_state *cs) {
    return cs->blocks_compressed == 0 ? B3_CHUNK_START : 0u;
}

static void b3_chunk_update(b3_chunk_state *cs, const uint8_t *input, size_t len) {
    while (len > 0) {
        if (cs->buf_len == B3_BLOCK_LEN) {
            uint32_t words[16];
            b3_compress(cs->cv, cs->buf, cs->chunk_counter, B3_BLOCK_LEN,
                        b3_chunk_start_flag(cs), words);
            memcpy(cs->cv, words, 8 * sizeof(uint32_t));
            cs->blocks_compressed++;
            memset(cs->buf, 0, B3_BLOCK_LEN);
            cs->buf_len = 0;
        }
        size_t want = (size_t)(B3_BLOCK_LEN - cs->buf_len);
        size_t take = len < want ? len : want;
        memcpy(cs->buf + cs->buf_len, input, take);
        cs->buf_len = (uint8_t)(cs->buf_len + take);
        input += take;
        len -= take;
    }
}

static b3_output b3_chunk_output(const b3_chunk_state *cs) {
    b3_output o;
    memcpy(o.input_cv, cs->cv, sizeof(o.input_cv));
    memcpy(o.block, cs->buf, B3_BLOCK_LEN);
    o.block_len = (uint32_t)cs->buf_len;
    o.counter = cs->chunk_counter;
    o.flags = b3_chunk_start_flag(cs) | B3_CHUNK_END;
    return o;
}

static b3_output b3_parent_output(const uint32_t left_cv[8], const uint32_t right_cv[8]) {
    b3_output o;
    memcpy(o.input_cv, B3_IV, sizeof(B3_IV));
    for (size_t i = 0; i < 8; ++i) {
        b3_store32_le(o.block + i * 4, left_cv[i]);
        b3_store32_le(o.block + 32 + i * 4, right_cv[i]);
    }
    o.block_len = B3_BLOCK_LEN;
    o.counter = 0;
    o.flags = B3_PARENT;
    return o;
}

static void b3_parent_cv(const uint32_t left_cv[8], const uint32_t right_cv[8],
                         uint32_t out_cv[8]) {
    b3_output o = b3_parent_output(left_cv, right_cv);
    b3_output_chaining_value(&o, out_cv);
}

typedef struct {
    b3_chunk_state chunk;
    uint32_t       cv_stack[B3_MAX_DEPTH][8];
    uint8_t        cv_stack_len;
} b3_hasher;

static void b3_hasher_init(b3_hasher *h) {
    b3_chunk_init(&h->chunk, 0);
    h->cv_stack_len = 0;
}

static void b3_hasher_push_cv(b3_hasher *h, const uint32_t cv[8]) {
    memcpy(h->cv_stack[h->cv_stack_len], cv, 8 * sizeof(uint32_t));
    h->cv_stack_len++;
}

static void b3_hasher_add_chunk_cv(b3_hasher *h, uint32_t new_cv[8], uint64_t total_chunks) {
    while ((total_chunks & 1u) == 0u) {
        h->cv_stack_len--;
        b3_parent_cv(h->cv_stack[h->cv_stack_len], new_cv, new_cv);
        total_chunks >>= 1;
    }
    b3_hasher_push_cv(h, new_cv);
}

static void b3_hasher_update(b3_hasher *h, const uint8_t *input, size_t len) {
    while (len > 0) {
        if (b3_chunk_len(&h->chunk) == B3_CHUNK_LEN) {
            b3_output co = b3_chunk_output(&h->chunk);
            uint32_t cv[8];
            b3_output_chaining_value(&co, cv);
            uint64_t total_chunks = h->chunk.chunk_counter + 1;
            b3_hasher_add_chunk_cv(h, cv, total_chunks);
            b3_chunk_init(&h->chunk, total_chunks);
        }
        size_t want = B3_CHUNK_LEN - b3_chunk_len(&h->chunk);
        size_t take = len < want ? len : want;
        b3_chunk_update(&h->chunk, input, take);
        input += take;
        len -= take;
    }
}

static void b3_hasher_finalize(const b3_hasher *h, uint8_t out[B3_OUT_LEN]) {
    b3_output o = b3_chunk_output(&h->chunk);
    size_t remaining = (size_t)h->cv_stack_len;
    while (remaining > 0) {
        remaining--;
        uint32_t right_cv[8];
        b3_output_chaining_value(&o, right_cv);
        o = b3_parent_output(h->cv_stack[remaining], right_cv);
    }
    b3_output_root_bytes(&o, out);
}

/* ---------------- OCaml C Stubs ---------------- */

static struct custom_operations b3_hasher_ops = {
    "unison.blake3.hasher",
    custom_finalize_default,
    custom_compare_default,
    custom_hash_default,
    custom_serialize_default,
    custom_deserialize_default,
    custom_compare_ext_default,
    custom_fixed_length_default
};

#define B3_hasher_val(v) ((b3_hasher *)Data_custom_val(v))

static void check_bounds(value v_buf, intnat ofs, intnat len) {
    intnat total = (intnat)caml_string_length(v_buf);
    if (ofs < 0 || len < 0 || ofs > total || len > total - ofs) {
        caml_invalid_argument("Blake3: index out of bounds");
    }
}

CAMLprim value unison_blake3_create(value v_unit) {
    CAMLparam1(v_unit);
    CAMLlocal1(v_st);
    v_st = caml_alloc_custom(&b3_hasher_ops, sizeof(b3_hasher), 0, 1);
    b3_hasher_init(B3_hasher_val(v_st));
    CAMLreturn(v_st);
}

CAMLprim value unison_blake3_update(value v_st, value v_buf, value v_ofs, value v_len) {
    CAMLparam4(v_st, v_buf, v_ofs, v_len);
    intnat ofs = Long_val(v_ofs);
    intnat len = Long_val(v_len);
    check_bounds(v_buf, ofs, len);
    if (len > 0) {
        b3_hasher_update(B3_hasher_val(v_st),
                         (const uint8_t *)Bytes_val(v_buf) + ofs,
                         (size_t)len);
    }
    CAMLreturn(Val_unit);
}

CAMLprim value unison_blake3_finalize(value v_st) {
    CAMLparam1(v_st);
    CAMLlocal1(v_out);
    uint8_t digest[B3_OUT_LEN];
    b3_hasher_finalize(B3_hasher_val(v_st), digest);
    v_out = caml_alloc_string(B3_OUT_LEN);
    memcpy(Bytes_val(v_out), digest, B3_OUT_LEN);
    CAMLreturn(v_out);
}

CAMLprim value unison_blake3_hash(value v_buf, value v_ofs, value v_len) {
    CAMLparam3(v_buf, v_ofs, v_len);
    CAMLlocal1(v_out);
    intnat ofs = Long_val(v_ofs);
    intnat len = Long_val(v_len);
    check_bounds(v_buf, ofs, len);
    b3_hasher h;
    b3_hasher_init(&h);
    if (len > 0) {
        b3_hasher_update(&h, (const uint8_t *)Bytes_val(v_buf) + ofs, (size_t)len);
    }
    uint8_t digest[B3_OUT_LEN];
    b3_hasher_finalize(&h, digest);
    v_out = caml_alloc_string(B3_OUT_LEN);
    memcpy(Bytes_val(v_out), digest, B3_OUT_LEN);
    CAMLreturn(v_out);
}
