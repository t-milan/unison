#if defined(__x86_64__)
#ifdef _WIN32
#include "vendor/blake3/blake3_avx512_x86-64_windows_gnu.S"
#else
#include "vendor/blake3/blake3_avx512_x86-64_unix.S"
#endif
#endif
