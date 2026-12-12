/* Unison file synchronizer: src/blake3_stubs.c
 * Self-contained BLAKE3 v1.0 implementation + OCaml C stubs (ADR-0006).
 *
 * Follows the official BLAKE3 specification (256-bit output, 64-byte blocks,
 * 1024-byte chunks, binary Merkle tree CV stack). Zero external dependencies.
 *
 * Includes runtime-dispatched 8-way AVX2 and 4-way SSE4.1 multi-chunk SIMD
 * on x86-64 (GCC/Clang target attributes) plus an unrolled scalar fallback.
 */

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#else
#include <unistd.h>
#include <errno.h>
#endif

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include <caml/mlvalues.h>
#include <caml/memory.h>
#include <caml/alloc.h>
#include <caml/custom.h>
#include <caml/fail.h>
#include <caml/threads.h>
#include <caml/unixsupport.h>

#include "blake3_c.h"
#include "win_storage.h"

#if (defined(__x86_64__) || defined(_M_X64)) && (defined(__GNUC__) || defined(__clang__))
#define UNISON_B3_X86_SIMD 1
#include <immintrin.h>
#include <cpuid.h>
#else
#define UNISON_B3_X86_SIMD 0
#endif

#define B3_OUT_LEN    UNISON_B3_OUT_LEN
#define B3_BLOCK_LEN  UNISON_B3_BLOCK_LEN
#define B3_CHUNK_LEN  UNISON_B3_CHUNK_LEN

#define B3_CHUNK_START (1u << 0)
#define B3_CHUNK_END   (1u << 1)
#define B3_PARENT      (1u << 2)
#define B3_ROOT        (1u << 3)

static const uint32_t B3_IV[8] = {
    0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
    0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u,
};

static inline uint32_t b3_rotr32(uint32_t x, unsigned int n) {
    return (x >> n) | (x << (32u - n));
}

static inline uint32_t b3_load32_le(const uint8_t *p) {
    uint32_t w;
    memcpy(&w, p, sizeof(w));
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    w = ((w & 0x000000FFu) << 24)
      | ((w & 0x0000FF00u) << 8)
      | ((w & 0x00FF0000u) >> 8)
      | ((w & 0xFF000000u) >> 24);
#endif
    return w;
}

static inline void b3_store32_le(uint8_t *p, uint32_t w) {
    p[0] = (uint8_t)(w & 0xFFu);
    p[1] = (uint8_t)((w >> 8) & 0xFFu);
    p[2] = (uint8_t)((w >> 16) & 0xFFu);
    p[3] = (uint8_t)((w >> 24) & 0xFFu);
}

#define B3_G_SCALAR(st, a, b, c, d, mx, my) do { \
    (st)[a] = (st)[a] + (st)[b] + (mx);          \
    (st)[d] = b3_rotr32((st)[d] ^ (st)[a], 16);  \
    (st)[c] = (st)[c] + (st)[d];                 \
    (st)[b] = b3_rotr32((st)[b] ^ (st)[c], 12);  \
    (st)[a] = (st)[a] + (st)[b] + (my);          \
    (st)[d] = b3_rotr32((st)[d] ^ (st)[a], 8);   \
    (st)[c] = (st)[c] + (st)[d];                 \
    (st)[b] = b3_rotr32((st)[b] ^ (st)[c], 7);   \
} while (0)

#define B3_ROUND_SCALAR(st, m, i0,i1,i2,i3,i4,i5,i6,i7,i8,i9,i10,i11,i12,i13,i14,i15) do { \
    B3_G_SCALAR(st, 0, 4,  8, 12, m[i0],  m[i1]);  \
    B3_G_SCALAR(st, 1, 5,  9, 13, m[i2],  m[i3]);  \
    B3_G_SCALAR(st, 2, 6, 10, 14, m[i4],  m[i5]);  \
    B3_G_SCALAR(st, 3, 7, 11, 15, m[i6],  m[i7]);  \
    B3_G_SCALAR(st, 0, 5, 10, 15, m[i8],  m[i9]);  \
    B3_G_SCALAR(st, 1, 6, 11, 12, m[i10], m[i11]); \
    B3_G_SCALAR(st, 2, 7,  8, 13, m[i12], m[i13]); \
    B3_G_SCALAR(st, 3, 4,  9, 14, m[i14], m[i15]); \
} while (0)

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

    /* 7 unrolled rounds using static BLAKE3 message schedule */
    B3_ROUND_SCALAR(st, m,  0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15);
    B3_ROUND_SCALAR(st, m,  2, 6, 3,10, 7, 0, 4,13, 1,11,12, 5, 9,14,15, 8);
    B3_ROUND_SCALAR(st, m,  3, 4,10,12,13, 2, 7,14, 6, 5, 9, 0,11,15, 8, 1);
    B3_ROUND_SCALAR(st, m, 10, 7,12, 9,14, 3,13,15, 4, 0,11, 2, 5, 8, 1, 6);
    B3_ROUND_SCALAR(st, m, 12,13, 9,11,15,10,14, 8, 7, 2, 5, 3, 0, 1, 6, 4);
    B3_ROUND_SCALAR(st, m,  9,14,11, 5, 8,12,15, 1,13, 3, 0,10, 2, 6, 4, 7);
    B3_ROUND_SCALAR(st, m, 11,15, 5, 0, 1, 9, 8, 6,14,10, 2,12, 3, 4, 7,13);

    for (size_t i = 0; i < 8; ++i) {
        st[i] ^= st[i + 8];
        st[i + 8] ^= cv[i];
    }
    memcpy(out, st, sizeof(st));
}

/* ---------------- x86-64 Runtime-Dispatched SIMD ---------------- */

#if UNISON_B3_X86_SIMD

enum {
    B3_SIMD_UNKNOWN = 0,
    B3_SIMD_SCALAR  = 1,
    B3_SIMD_SSE41   = 2,
    B3_SIMD_AVX2    = 3
};

static int b3_simd_level_cache = B3_SIMD_UNKNOWN;

static int b3_detect_simd(void) {
    int level = __atomic_load_n(&b3_simd_level_cache, __ATOMIC_ACQUIRE);
    if (level != B3_SIMD_UNKNOWN) {
        return level;
    }
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    level = B3_SIMD_SCALAR;
    if (__get_cpuid(1, &eax, &ebx, &ecx, &edx)) {
        int has_sse41   = (ecx & (1u << 19)) != 0;
        int has_osxsave = (ecx & (1u << 27)) != 0;
        if (has_sse41) {
            level = B3_SIMD_SSE41;
        }
        if (has_osxsave) {
            unsigned int xcr0_lo = 0, xcr0_hi = 0;
            /* xgetbv (ecx = 0) */
            __asm__ __volatile__(".byte 0x0f, 0x01, 0xd0"
                                 : "=a"(xcr0_lo), "=d"(xcr0_hi)
                                 : "c"(0));
            if ((xcr0_lo & 0x6u) == 0x6u) {
                unsigned int eax7 = 0, ebx7 = 0, ecx7 = 0, edx7 = 0;
                if (__get_cpuid_count(7, 0, &eax7, &ebx7, &ecx7, &edx7)) {
                    if ((ebx7 & (1u << 5)) != 0) {
                        level = B3_SIMD_AVX2;
                    }
                }
            }
        }
    }
    __atomic_store_n(&b3_simd_level_cache, level, __ATOMIC_RELEASE);
    return level;
}

/* 8-way parallel chunk hashing with AVX2 (processes 8 * 1024 = 8192 bytes) */
__attribute__((target("avx2")))
static void b3_hash8_avx2(const uint8_t *input, uint64_t counter, uint32_t out_cvs[8][8]) {
    const __m256i rot16 = _mm256_setr_epi8(
        2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13,
        2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13);
    const __m256i rot8 = _mm256_setr_epi8(
        1,2,3,0, 5,6,7,4, 9,10,11,8, 13,14,15,12,
        1,2,3,0, 5,6,7,4, 9,10,11,8, 13,14,15,12);

    const __m256i iv0 = _mm256_set1_epi32((int)B3_IV[0]);
    const __m256i iv1 = _mm256_set1_epi32((int)B3_IV[1]);
    const __m256i iv2 = _mm256_set1_epi32((int)B3_IV[2]);
    const __m256i iv3 = _mm256_set1_epi32((int)B3_IV[3]);

    __m256i cv[8] = {
        iv0, iv1, iv2, iv3,
        _mm256_set1_epi32((int)B3_IV[4]),
        _mm256_set1_epi32((int)B3_IV[5]),
        _mm256_set1_epi32((int)B3_IV[6]),
        _mm256_set1_epi32((int)B3_IV[7]),
    };

    const __m256i ctr_lo = _mm256_setr_epi32(
        (int)(uint32_t)(counter + 0), (int)(uint32_t)(counter + 1),
        (int)(uint32_t)(counter + 2), (int)(uint32_t)(counter + 3),
        (int)(uint32_t)(counter + 4), (int)(uint32_t)(counter + 5),
        (int)(uint32_t)(counter + 6), (int)(uint32_t)(counter + 7));
    const __m256i ctr_hi = _mm256_setr_epi32(
        (int)(uint32_t)((counter + 0) >> 32), (int)(uint32_t)((counter + 1) >> 32),
        (int)(uint32_t)((counter + 2) >> 32), (int)(uint32_t)((counter + 3) >> 32),
        (int)(uint32_t)((counter + 4) >> 32), (int)(uint32_t)((counter + 5) >> 32),
        (int)(uint32_t)((counter + 6) >> 32), (int)(uint32_t)((counter + 7) >> 32));
    const __m256i v_blen = _mm256_set1_epi32((int)B3_BLOCK_LEN);

    const uint8_t *p0 = input + 0 * B3_CHUNK_LEN;
    const uint8_t *p1 = input + 1 * B3_CHUNK_LEN;
    const uint8_t *p2 = input + 2 * B3_CHUNK_LEN;
    const uint8_t *p3 = input + 3 * B3_CHUNK_LEN;
    const uint8_t *p4 = input + 4 * B3_CHUNK_LEN;
    const uint8_t *p5 = input + 5 * B3_CHUNK_LEN;
    const uint8_t *p6 = input + 6 * B3_CHUNK_LEN;
    const uint8_t *p7 = input + 7 * B3_CHUNK_LEN;

#define B3_AVX2_G(v, a, b, c, d, mx, my) do {                                  \
    (v)[a] = _mm256_add_epi32(_mm256_add_epi32((v)[a], (v)[b]), (mx));         \
    (v)[d] = _mm256_shuffle_epi8(_mm256_xor_si256((v)[d], (v)[a]), rot16);     \
    (v)[c] = _mm256_add_epi32((v)[c], (v)[d]);                                 \
    { __m256i _t = _mm256_xor_si256((v)[b], (v)[c]);                           \
      (v)[b] = _mm256_or_si256(_mm256_srli_epi32(_t, 12), _mm256_slli_epi32(_t, 20)); } \
    (v)[a] = _mm256_add_epi32(_mm256_add_epi32((v)[a], (v)[b]), (my));         \
    (v)[d] = _mm256_shuffle_epi8(_mm256_xor_si256((v)[d], (v)[a]), rot8);      \
    (v)[c] = _mm256_add_epi32((v)[c], (v)[d]);                                 \
    { __m256i _t = _mm256_xor_si256((v)[b], (v)[c]);                           \
      (v)[b] = _mm256_or_si256(_mm256_srli_epi32(_t, 7), _mm256_slli_epi32(_t, 25)); }  \
} while (0)

#define B3_AVX2_ROUND(v, m, i0,i1,i2,i3,i4,i5,i6,i7,i8,i9,i10,i11,i12,i13,i14,i15) do { \
    B3_AVX2_G(v, 0, 4,  8, 12, m[i0],  m[i1]);  \
    B3_AVX2_G(v, 1, 5,  9, 13, m[i2],  m[i3]);  \
    B3_AVX2_G(v, 2, 6, 10, 14, m[i4],  m[i5]);  \
    B3_AVX2_G(v, 3, 7, 11, 15, m[i6],  m[i7]);  \
    B3_AVX2_G(v, 0, 5, 10, 15, m[i8],  m[i9]);  \
    B3_AVX2_G(v, 1, 6, 11, 12, m[i10], m[i11]); \
    B3_AVX2_G(v, 2, 7,  8, 13, m[i12], m[i13]); \
    B3_AVX2_G(v, 3, 4,  9, 14, m[i14], m[i15]); \
} while (0)

    for (size_t blk = 0; blk < 16; ++blk) {
        size_t bofs = blk * B3_BLOCK_LEN;
        __m256i m[16];
        for (size_t q = 0; q < 4; ++q) {
            size_t off = bofs + q * 16;
            __m256i t0 = _mm256_inserti128_si256(
                _mm256_castsi128_si256(_mm_loadu_si128((const __m128i *)(p0 + off))),
                _mm_loadu_si128((const __m128i *)(p4 + off)), 1);
            __m256i t1 = _mm256_inserti128_si256(
                _mm256_castsi128_si256(_mm_loadu_si128((const __m128i *)(p1 + off))),
                _mm_loadu_si128((const __m128i *)(p5 + off)), 1);
            __m256i t2 = _mm256_inserti128_si256(
                _mm256_castsi128_si256(_mm_loadu_si128((const __m128i *)(p2 + off))),
                _mm_loadu_si128((const __m128i *)(p6 + off)), 1);
            __m256i t3 = _mm256_inserti128_si256(
                _mm256_castsi128_si256(_mm_loadu_si128((const __m128i *)(p3 + off))),
                _mm_loadu_si128((const __m128i *)(p7 + off)), 1);

            __m256i u0 = _mm256_unpacklo_epi32(t0, t1);
            __m256i u1 = _mm256_unpackhi_epi32(t0, t1);
            __m256i u2 = _mm256_unpacklo_epi32(t2, t3);
            __m256i u3 = _mm256_unpackhi_epi32(t2, t3);

            m[q * 4 + 0] = _mm256_unpacklo_epi64(u0, u2);
            m[q * 4 + 1] = _mm256_unpackhi_epi64(u0, u2);
            m[q * 4 + 2] = _mm256_unpacklo_epi64(u1, u3);
            m[q * 4 + 3] = _mm256_unpackhi_epi64(u1, u3);
        }

        uint32_t fl = (blk == 0 ? B3_CHUNK_START : 0u)
                    | (blk == 15 ? B3_CHUNK_END : 0u);
        __m256i v[16] = {
            cv[0], cv[1], cv[2], cv[3],
            cv[4], cv[5], cv[6], cv[7],
            iv0, iv1, iv2, iv3,
            ctr_lo, ctr_hi, v_blen, _mm256_set1_epi32((int)fl)
        };

        B3_AVX2_ROUND(v, m,  0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15);
        B3_AVX2_ROUND(v, m,  2, 6, 3,10, 7, 0, 4,13, 1,11,12, 5, 9,14,15, 8);
        B3_AVX2_ROUND(v, m,  3, 4,10,12,13, 2, 7,14, 6, 5, 9, 0,11,15, 8, 1);
        B3_AVX2_ROUND(v, m, 10, 7,12, 9,14, 3,13,15, 4, 0,11, 2, 5, 8, 1, 6);
        B3_AVX2_ROUND(v, m, 12,13, 9,11,15,10,14, 8, 7, 2, 5, 3, 0, 1, 6, 4);
        B3_AVX2_ROUND(v, m,  9,14,11, 5, 8,12,15, 1,13, 3, 0,10, 2, 6, 4, 7);
        B3_AVX2_ROUND(v, m, 11,15, 5, 0, 1, 9, 8, 6,14,10, 2,12, 3, 4, 7,13);

        for (size_t i = 0; i < 8; ++i) {
            cv[i] = _mm256_xor_si256(v[i], v[i + 8]);
        }
    }

#undef B3_AVX2_ROUND
#undef B3_AVX2_G

    /* Transpose cv[0..7] from 8-lane SoA back to out_cvs[0..7][0..7] AoS */
    for (size_t half = 0; half < 2; ++half) {
        __m256i r0 = cv[half * 4 + 0];
        __m256i r1 = cv[half * 4 + 1];
        __m256i r2 = cv[half * 4 + 2];
        __m256i r3 = cv[half * 4 + 3];

        __m256i u0 = _mm256_unpacklo_epi32(r0, r1);
        __m256i u1 = _mm256_unpackhi_epi32(r0, r1);
        __m256i u2 = _mm256_unpacklo_epi32(r2, r3);
        __m256i u3 = _mm256_unpackhi_epi32(r2, r3);

        __m256i c04 = _mm256_unpacklo_epi64(u0, u2);
        __m256i c15 = _mm256_unpackhi_epi64(u0, u2);
        __m256i c26 = _mm256_unpacklo_epi64(u1, u3);
        __m256i c37 = _mm256_unpackhi_epi64(u1, u3);

        size_t wofs = half * 4;
        _mm_storeu_si128((__m128i *)(out_cvs[0] + wofs), _mm256_castsi256_si128(c04));
        _mm_storeu_si128((__m128i *)(out_cvs[1] + wofs), _mm256_castsi256_si128(c15));
        _mm_storeu_si128((__m128i *)(out_cvs[2] + wofs), _mm256_castsi256_si128(c26));
        _mm_storeu_si128((__m128i *)(out_cvs[3] + wofs), _mm256_castsi256_si128(c37));

        _mm_storeu_si128((__m128i *)(out_cvs[4] + wofs), _mm256_extracti128_si256(c04, 1));
        _mm_storeu_si128((__m128i *)(out_cvs[5] + wofs), _mm256_extracti128_si256(c15, 1));
        _mm_storeu_si128((__m128i *)(out_cvs[6] + wofs), _mm256_extracti128_si256(c26, 1));
        _mm_storeu_si128((__m128i *)(out_cvs[7] + wofs), _mm256_extracti128_si256(c37, 1));
    }
}

/* 4-way parallel chunk hashing with SSE4.1 (processes 4 * 1024 = 4096 bytes) */
__attribute__((target("sse4.1")))
static void b3_hash4_sse41(const uint8_t *input, uint64_t counter, uint32_t out_cvs[4][8]) {
    const __m128i rot16 = _mm_setr_epi8(2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13);
    const __m128i rot8  = _mm_setr_epi8(1,2,3,0, 5,6,7,4, 9,10,11,8, 13,14,15,12);

    const __m128i iv0 = _mm_set1_epi32((int)B3_IV[0]);
    const __m128i iv1 = _mm_set1_epi32((int)B3_IV[1]);
    const __m128i iv2 = _mm_set1_epi32((int)B3_IV[2]);
    const __m128i iv3 = _mm_set1_epi32((int)B3_IV[3]);

    __m128i cv[8] = {
        iv0, iv1, iv2, iv3,
        _mm_set1_epi32((int)B3_IV[4]),
        _mm_set1_epi32((int)B3_IV[5]),
        _mm_set1_epi32((int)B3_IV[6]),
        _mm_set1_epi32((int)B3_IV[7]),
    };

    const __m128i ctr_lo = _mm_setr_epi32(
        (int)(uint32_t)(counter + 0), (int)(uint32_t)(counter + 1),
        (int)(uint32_t)(counter + 2), (int)(uint32_t)(counter + 3));
    const __m128i ctr_hi = _mm_setr_epi32(
        (int)(uint32_t)((counter + 0) >> 32), (int)(uint32_t)((counter + 1) >> 32),
        (int)(uint32_t)((counter + 2) >> 32), (int)(uint32_t)((counter + 3) >> 32));
    const __m128i v_blen = _mm_set1_epi32((int)B3_BLOCK_LEN);

    const uint8_t *p0 = input + 0 * B3_CHUNK_LEN;
    const uint8_t *p1 = input + 1 * B3_CHUNK_LEN;
    const uint8_t *p2 = input + 2 * B3_CHUNK_LEN;
    const uint8_t *p3 = input + 3 * B3_CHUNK_LEN;

#define B3_SSE_G(v, a, b, c, d, mx, my) do {                              \
    (v)[a] = _mm_add_epi32(_mm_add_epi32((v)[a], (v)[b]), (mx));          \
    (v)[d] = _mm_shuffle_epi8(_mm_xor_si128((v)[d], (v)[a]), rot16);      \
    (v)[c] = _mm_add_epi32((v)[c], (v)[d]);                               \
    { __m128i _t = _mm_xor_si128((v)[b], (v)[c]);                         \
      (v)[b] = _mm_or_si128(_mm_srli_epi32(_t, 12), _mm_slli_epi32(_t, 20)); } \
    (v)[a] = _mm_add_epi32(_mm_add_epi32((v)[a], (v)[b]), (my));          \
    (v)[d] = _mm_shuffle_epi8(_mm_xor_si128((v)[d], (v)[a]), rot8);       \
    (v)[c] = _mm_add_epi32((v)[c], (v)[d]);                               \
    { __m128i _t = _mm_xor_si128((v)[b], (v)[c]);                         \
      (v)[b] = _mm_or_si128(_mm_srli_epi32(_t, 7), _mm_slli_epi32(_t, 25)); }  \
} while (0)

#define B3_SSE_ROUND(v, m, i0,i1,i2,i3,i4,i5,i6,i7,i8,i9,i10,i11,i12,i13,i14,i15) do { \
    B3_SSE_G(v, 0, 4,  8, 12, m[i0],  m[i1]);  \
    B3_SSE_G(v, 1, 5,  9, 13, m[i2],  m[i3]);  \
    B3_SSE_G(v, 2, 6, 10, 14, m[i4],  m[i5]);  \
    B3_SSE_G(v, 3, 7, 11, 15, m[i6],  m[i7]);  \
    B3_SSE_G(v, 0, 5, 10, 15, m[i8],  m[i9]);  \
    B3_SSE_G(v, 1, 6, 11, 12, m[i10], m[i11]); \
    B3_SSE_G(v, 2, 7,  8, 13, m[i12], m[i13]); \
    B3_SSE_G(v, 3, 4,  9, 14, m[i14], m[i15]); \
} while (0)

    for (size_t blk = 0; blk < 16; ++blk) {
        size_t bofs = blk * B3_BLOCK_LEN;
        __m128i m[16];
        for (size_t q = 0; q < 4; ++q) {
            size_t off = bofs + q * 16;
            __m128i t0 = _mm_loadu_si128((const __m128i *)(p0 + off));
            __m128i t1 = _mm_loadu_si128((const __m128i *)(p1 + off));
            __m128i t2 = _mm_loadu_si128((const __m128i *)(p2 + off));
            __m128i t3 = _mm_loadu_si128((const __m128i *)(p3 + off));

            __m128i u0 = _mm_unpacklo_epi32(t0, t1);
            __m128i u1 = _mm_unpackhi_epi32(t0, t1);
            __m128i u2 = _mm_unpacklo_epi32(t2, t3);
            __m128i u3 = _mm_unpackhi_epi32(t2, t3);

            m[q * 4 + 0] = _mm_unpacklo_epi64(u0, u2);
            m[q * 4 + 1] = _mm_unpackhi_epi64(u0, u2);
            m[q * 4 + 2] = _mm_unpacklo_epi64(u1, u3);
            m[q * 4 + 3] = _mm_unpackhi_epi64(u1, u3);
        }

        uint32_t fl = (blk == 0 ? B3_CHUNK_START : 0u)
                    | (blk == 15 ? B3_CHUNK_END : 0u);
        __m128i v[16] = {
            cv[0], cv[1], cv[2], cv[3],
            cv[4], cv[5], cv[6], cv[7],
            iv0, iv1, iv2, iv3,
            ctr_lo, ctr_hi, v_blen, _mm_set1_epi32((int)fl)
        };

        B3_SSE_ROUND(v, m,  0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15);
        B3_SSE_ROUND(v, m,  2, 6, 3,10, 7, 0, 4,13, 1,11,12, 5, 9,14,15, 8);
        B3_SSE_ROUND(v, m,  3, 4,10,12,13, 2, 7,14, 6, 5, 9, 0,11,15, 8, 1);
        B3_SSE_ROUND(v, m, 10, 7,12, 9,14, 3,13,15, 4, 0,11, 2, 5, 8, 1, 6);
        B3_SSE_ROUND(v, m, 12,13, 9,11,15,10,14, 8, 7, 2, 5, 3, 0, 1, 6, 4);
        B3_SSE_ROUND(v, m,  9,14,11, 5, 8,12,15, 1,13, 3, 0,10, 2, 6, 4, 7);
        B3_SSE_ROUND(v, m, 11,15, 5, 0, 1, 9, 8, 6,14,10, 2,12, 3, 4, 7,13);

        for (size_t i = 0; i < 8; ++i) {
            cv[i] = _mm_xor_si128(v[i], v[i + 8]);
        }
    }

#undef B3_SSE_ROUND
#undef B3_SSE_G

    for (size_t half = 0; half < 2; ++half) {
        __m128i r0 = cv[half * 4 + 0];
        __m128i r1 = cv[half * 4 + 1];
        __m128i r2 = cv[half * 4 + 2];
        __m128i r3 = cv[half * 4 + 3];

        __m128i u0 = _mm_unpacklo_epi32(r0, r1);
        __m128i u1 = _mm_unpackhi_epi32(r0, r1);
        __m128i u2 = _mm_unpacklo_epi32(r2, r3);
        __m128i u3 = _mm_unpackhi_epi32(r2, r3);

        size_t wofs = half * 4;
        _mm_storeu_si128((__m128i *)(out_cvs[0] + wofs), _mm_unpacklo_epi64(u0, u2));
        _mm_storeu_si128((__m128i *)(out_cvs[1] + wofs), _mm_unpackhi_epi64(u0, u2));
        _mm_storeu_si128((__m128i *)(out_cvs[2] + wofs), _mm_unpacklo_epi64(u1, u3));
        _mm_storeu_si128((__m128i *)(out_cvs[3] + wofs), _mm_unpackhi_epi64(u1, u3));
    }
}

#endif /* UNISON_B3_X86_SIMD */

/* ---------------- Core Chunk & Merkle Tree State ---------------- */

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

static void b3_chunk_init(unison_b3_chunk_state *cs, uint64_t counter) {
    memcpy(cs->cv, B3_IV, sizeof(B3_IV));
    cs->chunk_counter = counter;
    cs->buf_len = 0;
    cs->blocks_compressed = 0;
}

static inline size_t b3_chunk_len(const unison_b3_chunk_state *cs) {
    return (size_t)B3_BLOCK_LEN * (size_t)cs->blocks_compressed + (size_t)cs->buf_len;
}

static inline uint32_t b3_chunk_start_flag(const unison_b3_chunk_state *cs) {
    return cs->blocks_compressed == 0 ? B3_CHUNK_START : 0u;
}

static void b3_chunk_update(unison_b3_chunk_state *cs, const uint8_t *input, size_t len) {
    /* Fast path: when buffer is empty, compress full 64-byte blocks directly
       from input while keeping at least 1 byte for the final block. */
    if (cs->buf_len == 0 && len > B3_BLOCK_LEN) {
        while (len > B3_BLOCK_LEN) {
            uint32_t words[16];
            b3_compress(cs->cv, input, cs->chunk_counter, B3_BLOCK_LEN,
                        b3_chunk_start_flag(cs), words);
            memcpy(cs->cv, words, 8 * sizeof(uint32_t));
            cs->blocks_compressed++;
            input += B3_BLOCK_LEN;
            len -= B3_BLOCK_LEN;
        }
    }
    while (len > 0) {
        if (cs->buf_len == B3_BLOCK_LEN) {
            uint32_t words[16];
            b3_compress(cs->cv, cs->buf, cs->chunk_counter, B3_BLOCK_LEN,
                        b3_chunk_start_flag(cs), words);
            memcpy(cs->cv, words, 8 * sizeof(uint32_t));
            cs->blocks_compressed++;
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

static b3_output b3_chunk_output(const unison_b3_chunk_state *cs) {
    b3_output o;
    memcpy(o.input_cv, cs->cv, sizeof(o.input_cv));
    memcpy(o.block, cs->buf, cs->buf_len);
    if (cs->buf_len < B3_BLOCK_LEN) {
        memset(o.block + cs->buf_len, 0, B3_BLOCK_LEN - cs->buf_len);
    }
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

void unison_b3_hasher_init(unison_b3_hasher *h) {
    b3_chunk_init(&h->chunk, 0);
    h->cv_stack_len = 0;
}

static void b3_hasher_push_cv(unison_b3_hasher *h, const uint32_t cv[8]) {
    memcpy(h->cv_stack[h->cv_stack_len], cv, 8 * sizeof(uint32_t));
    h->cv_stack_len++;
}

static void b3_hasher_add_chunk_cv(unison_b3_hasher *h, uint32_t new_cv[8], uint64_t total_chunks) {
    while ((total_chunks & 1u) == 0u) {
        h->cv_stack_len--;
        b3_parent_cv(h->cv_stack[h->cv_stack_len], new_cv, new_cv);
        total_chunks >>= 1;
    }
    b3_hasher_push_cv(h, new_cv);
}

void unison_b3_hasher_update(unison_b3_hasher *h, const uint8_t *input, size_t len) {
    if (len == 0) return;

    /* Finish any partially filled current chunk first so SIMD runs aligned to
       chunk boundaries. */
    size_t clen = b3_chunk_len(&h->chunk);
    if (clen > 0) {
        size_t want = B3_CHUNK_LEN - clen;
        size_t take = len < want ? len : want;
        b3_chunk_update(&h->chunk, input, take);
        input += take;
        len -= take;
        if (len == 0) return;
        /* Current chunk is now complete and more bytes follow. */
        b3_output co = b3_chunk_output(&h->chunk);
        uint32_t cv[8];
        b3_output_chaining_value(&co, cv);
        uint64_t total_chunks = h->chunk.chunk_counter + 1;
        b3_hasher_add_chunk_cv(h, cv, total_chunks);
        b3_chunk_init(&h->chunk, total_chunks);
    }

#if UNISON_B3_X86_SIMD
    /* Strict '>' keeps at least 1 byte for h->chunk so finalize invariants hold. */
    if (len > 4 * B3_CHUNK_LEN) {
        int simd = b3_detect_simd();
        if (simd >= B3_SIMD_AVX2) {
            while (len > 8 * B3_CHUNK_LEN) {
                uint32_t cvs[8][8];
                uint64_t base_ctr = h->chunk.chunk_counter;
                b3_hash8_avx2(input, base_ctr, cvs);
                for (size_t k = 0; k < 8; ++k) {
                    b3_hasher_add_chunk_cv(h, cvs[k], base_ctr + k + 1);
                }
                h->chunk.chunk_counter = base_ctr + 8;
                input += 8 * B3_CHUNK_LEN;
                len -= 8 * B3_CHUNK_LEN;
            }
        }
        if (simd >= B3_SIMD_SSE41) {
            while (len > 4 * B3_CHUNK_LEN) {
                uint32_t cvs[4][8];
                uint64_t base_ctr = h->chunk.chunk_counter;
                b3_hash4_sse41(input, base_ctr, cvs);
                for (size_t k = 0; k < 4; ++k) {
                    b3_hasher_add_chunk_cv(h, cvs[k], base_ctr + k + 1);
                }
                h->chunk.chunk_counter = base_ctr + 4;
                input += 4 * B3_CHUNK_LEN;
                len -= 4 * B3_CHUNK_LEN;
            }
        }
    }
#endif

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

void unison_b3_hasher_finalize(const unison_b3_hasher *h, uint8_t out[B3_OUT_LEN]) {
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

#define B3_hasher_val(v) ((unison_b3_hasher *)Data_custom_val(v))

static void check_bounds(value v_buf, intnat ofs, intnat len) {
    intnat total = (intnat)caml_string_length(v_buf);
    if (ofs < 0 || len < 0 || ofs > total || len > total - ofs) {
        caml_invalid_argument("Blake3: index out of bounds");
    }
}

CAMLprim value unison_blake3_create(value v_unit) {
    CAMLparam1(v_unit);
    CAMLlocal1(v_st);
    v_st = caml_alloc_custom(&b3_hasher_ops, sizeof(unison_b3_hasher), 0, 1);
    unison_b3_hasher_init(B3_hasher_val(v_st));
    CAMLreturn(v_st);
}

CAMLprim value unison_blake3_update(value v_st, value v_buf, value v_ofs, value v_len) {
    CAMLparam4(v_st, v_buf, v_ofs, v_len);
    intnat ofs = Long_val(v_ofs);
    intnat len = Long_val(v_len);
    check_bounds(v_buf, ofs, len);
    if (len > 0) {
        unison_b3_hasher_update(B3_hasher_val(v_st),
                                (const uint8_t *)Bytes_val(v_buf) + ofs,
                                (size_t)len);
    }
    CAMLreturn(Val_unit);
}

CAMLprim value unison_blake3_update_int64(value v_st, value v_val) {
    CAMLparam2(v_st, v_val);
    uint64_t x = (uint64_t)Int64_val(v_val);
    uint8_t buf[8];
    buf[0] = (uint8_t)(x & 0xFFu);
    buf[1] = (uint8_t)((x >> 8) & 0xFFu);
    buf[2] = (uint8_t)((x >> 16) & 0xFFu);
    buf[3] = (uint8_t)((x >> 24) & 0xFFu);
    buf[4] = (uint8_t)((x >> 32) & 0xFFu);
    buf[5] = (uint8_t)((x >> 40) & 0xFFu);
    buf[6] = (uint8_t)((x >> 48) & 0xFFu);
    buf[7] = (uint8_t)((x >> 56) & 0xFFu);
    unison_b3_hasher_update(B3_hasher_val(v_st), buf, 8);
    CAMLreturn(Val_unit);
}

CAMLprim value unison_blake3_finalize(value v_st) {
    CAMLparam1(v_st);
    CAMLlocal1(v_out);
    uint8_t digest[B3_OUT_LEN];
    unison_b3_hasher_finalize(B3_hasher_val(v_st), digest);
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
    unison_b3_hasher h;
    unison_b3_hasher_init(&h);
    if (len > 0) {
        unison_b3_hasher_update(&h, (const uint8_t *)Bytes_val(v_buf) + ofs, (size_t)len);
    }
    uint8_t digest[B3_OUT_LEN];
    unison_b3_hasher_finalize(&h, digest);
    v_out = caml_alloc_string(B3_OUT_LEN);
    memcpy(Bytes_val(v_out), digest, B3_OUT_LEN);
    CAMLreturn(v_out);
}

/* Hash [v_len] bytes directly from OS file descriptor [v_fd] (or until EOF
 * when [v_len < 0]) into a C stack buffer while releasing the OCaml runtime
 * lock. Raises End_of_file on premature EOF when [v_len >= 0], or Unix_error
 * on I/O failure. */
CAMLprim value unison_blake3_fd(value v_fd, value v_len) {
    CAMLparam2(v_fd, v_len);
    CAMLlocal1(v_out);
    int64_t max_len = Int64_val(v_len);
    int bounded = (max_len >= 0);
    int64_t rem = max_len;
    int hit_eof = 0;

#ifdef _WIN32
    HANDLE fh = Handle_val(v_fd);
    DWORD io_err = 0;
#else
    int fd = Int_val(v_fd);
    int io_err = 0;
#endif

    unison_b3_hasher h;
    unison_b3_hasher_init(&h);

    /* Read in 64 KiB blocks without a heap allocation. */
    uint8_t buf[65536];

    caml_release_runtime_system();

    while (!bounded || rem > 0) {
        size_t want = sizeof(buf);
        if (bounded && (int64_t)want > rem) {
            want = (size_t)rem;
        }
#ifdef _WIN32
        DWORD nread = 0;
        BOOL ok = ReadFile(fh, buf, (DWORD)want, &nread, NULL);
        if (!ok) {
            DWORD e = GetLastError();
            if (e == ERROR_BROKEN_PIPE) {
                nread = 0;
            } else {
                io_err = e;
                break;
            }
        }
        if (nread == 0) {
            if (bounded && rem > 0) hit_eof = 1;
            break;
        }
        unison_b3_hasher_update(&h, buf, (size_t)nread);
        if (bounded) rem -= (int64_t)nread;
#else
        ssize_t nread;
        do {
            nread = read(fd, buf, want);
        } while (nread < 0 && errno == EINTR);
        if (nread < 0) {
            io_err = errno;
            break;
        }
        if (nread == 0) {
            if (bounded && rem > 0) hit_eof = 1;
            break;
        }
        unison_b3_hasher_update(&h, buf, (size_t)nread);
        if (bounded) rem -= (int64_t)nread;
#endif
    }

    uint8_t digest[B3_OUT_LEN];
    if (io_err == 0 && !hit_eof) {
        unison_b3_hasher_finalize(&h, digest);
    }

    caml_acquire_runtime_system();

    if (io_err != 0) {
#ifdef _WIN32
        win_storage_error(io_err, "blake3_fd", Nothing);
#else
        caml_unix_error(io_err, "blake3_fd", Nothing);
#endif
    }
    if (hit_eof) {
        caml_raise_end_of_file();
    }

    v_out = caml_alloc_string(B3_OUT_LEN);
    memcpy(Bytes_val(v_out), digest, B3_OUT_LEN);
    CAMLreturn(v_out);
}
