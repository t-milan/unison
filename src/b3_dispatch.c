/* The assembly backends are for x86-64 only. Other targets retain
   upstream's portable C implementation. */
#if !defined(__x86_64__)
#define BLAKE3_NO_SSE2
#define BLAKE3_NO_SSE41
#define BLAKE3_NO_AVX2
#define BLAKE3_NO_AVX512
#endif
#include "vendor/blake3/blake3_dispatch.c"
