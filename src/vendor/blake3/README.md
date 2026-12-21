# BLAKE3 1.8.2

These files come from the [official C implementation](https://github.com/BLAKE3-team/BLAKE3/tree/df610ddc3b93841ffc59a87e3da659a15910eb46/c)
at `df610ddc3b93841ffc59a87e3da659a15910eb46`. They are used under
[CC0 1.0](LICENSE_CC0). The upstream source files are unchanged.

For an update, copy `LICENSE_CC0` from the repository root. From `c/`
copy `blake3.c`, `blake3.h`, `blake3_impl.h`, `blake3_dispatch.c`,
`blake3_portable.c` and the eight GNU assembly files for Unix and MinGW.
Keep platform selection in [the Dune build](../../dune) and `src/b3_*`.
Recheck upstream build flags and run the digest, archive and transfer
[tests](../../../docs/TESTING.md#independent-drives-and-official-blake3).
