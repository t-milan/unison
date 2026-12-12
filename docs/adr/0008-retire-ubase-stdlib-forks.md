# ADR-0008: Retire Obsolete `ubase` Stdlib Forks (`Safelist`, `MyMap`, `Rx`, `Uarg`)

- **Status:** Accepted
- **Date:** 2026-12-10
- **Phase:** Phase 3.3 — Core Architectural Modernization

## Context

`src/ubase/` carried four 1996–2001 forks of OCaml standard library or regex modules:

1. **`Safelist` (`safelist.ml/.mli`)** — Created in 1999 because OCaml's `List.map`, `List.append`, `List.filter`, `List.combine`, etc. were non-tail-recursive and would overflow the stack on large directories.
2. **`MyMap` (`myMap.ml/.mli`)** — A 1996 copy of OCaml's `Map.Make` adding four Unison helpers (`findi`, `mapii`, `validate`, `m`). Notably, its `fold` traversed keys in reverse order compared to OCaml's modern `Map.S.fold`.
3. **`Rx` (`rx.ml/.mli`)** — Jérôme Vouillon's original ~840-line regex/glob DFA engine, which was later extracted and maintained externally as the `ocaml-re` (`re`) library. The vendored copy accumulated bugs (such as DFA state-cache key poisoning and trailing-backslash crashes) and lacked upstream maintenance.
4. **`Uarg` (`uarg.ml/.mli`)** — A 1996 fork of OCaml's `Arg` supporting `-opt=val`, bare boolean flags (`-batch`), and `System.argv ()` UTF-8 arguments. Only `src/ubase/prefs.ml` ever referenced it, and only 3 of its 8 `spec` variants (`Bool`, `Int`, `String`) were used, forcing dead `| _ -> assert false` branches throughout `prefs.ml`.

## Decision

Retire all four vendored modules and adopt OCaml 5 stdlib + `re`:

1. **`Safelist` → OCaml 5 `List`**:
   - Migrate all tail-recursive calls directly to `List` (`List.map`, `List.append`, `List.filter`, `List.filter_map`, `List.concat_map`, `List.combine`, etc. — tail-recursive in OCaml 5 via Tail-Modulo-Cons).
   - Keep stack safety on unbounded lists where stdlib `List.fold_right` and `List.flatten`/`List.concat` are not tail-recursive (`recon.ml`, `tree.ml`, `update.ml`, `files.ml`, `remote.ml`) by using `List.fold_left ... (List.rev ...)` and `List.concat_map Fun.id`.
   - Replace the sole `Safelist.transpose` call in `update.ml` (transposing a 2-root list) with `List.combine`, `Safelist.remove` with `List.filter`, and `Util.stringSetFromList` with `StringSet.of_list`.
   - Delete `src/ubase/safelist.ml` and `src/ubase/safelist.mli`.

2. **`MyMap` → OCaml 5 `Map.Make`**:
   - Define `Update.NameMap` and `Update.PathMap` directly over `Map.Make`.
   - Implement the four Unison-specific helpers cleanly on top of `Map.S`:
     - `m`: `Umarshal` codec via `Map.S.bindings` (preserving strictly increasing key order and byte-for-byte archive v25 compatibility).
     - `findi`: $O(\log N)$ stored-key lookup via `Map.S.find_first_opt (fun k -> Name.compare k x >= 0) m`.
     - `mapii`: in-order key-updating fold via `Map.S.fold` (which visits keys in strictly increasing order in stdlib `Map`).
     - `validate`: single-pass $O(N)$ ordering/duplicate check via `Map.S.to_seq`.
   - Delete `src/ubase/myMap.ml` and `src/ubase/myMap.mli`.

3. **`Rx` → `re` (`ocaml-re`)**:
   - Add `"re" {>= "1.10"}` to `unison.opam` and `re` to `src/dune` and `test/dune`.
   - Replace all `Rx` usages (`pred.ml`, `clroot.ml`, `files.ml`, `fspath.ml`, `name.ml`, `path.ml`, `terminal.ml`, `system_win.ml`) with `Re`, `Re.Posix.re ~opts:[`NoSub]`, and `Re.Glob.glob ~pathname:true ~period:true ~double_asterisk:false`.
   - Guard `Re.Glob.glob ~expand_braces:true` against trailing unescaped backslashes (which trigger an `Invalid_argument` inside `Re.Glob.explode`) so malformed user patterns consistently raise `Prefs.IllegalValue`.
   - Delete `src/ubase/rx.ml` and `src/ubase/rx.mli`.

4. **`Uarg` → Exhaustive 3-variant CLI parser in `Prefs`**:
   - Because OCaml stdlib `Arg` does not support Unison's `-opt=val` syntax or bare boolean flags (`-batch` without `true`/`false`), replace `Uarg` with an exhaustive 3-variant `pref_spec = Bool | Int | String` and a self-contained `parseArgv` using `Util.StringMap` lookup and `System.argv ()` inside `src/ubase/prefs.ml`.
   - Eliminates `Uarg.current` global mutable state and all dead `assert false` branches.
   - Delete `src/ubase/uarg.ml` and `src/ubase/uarg.mli`.

## Consequences

- **Net deletion of ~1,500 lines** of 1996–2001 vendored stdlib/regex code from `src/ubase/`.
- **Zero archive format break**: archive format remains v25 with identical serialized representation.
- **Better OCaml 5 multicore readiness**: `re` is pure and thread/Domain-safe; `List.map` / `List.append` use TMC with half the allocation of `Safelist`'s `rev (rev_map)`.
- **One minimal, pure-OCaml dependency added (`re`)**: already present in standard opam toolchains and installed in CI via `opam install dune re`.

## Directory retry ordering

The upstream `MyMap.fold` visited the right subtree first. Prepending each visited key produced an ascending list. With `Map.Make.fold`, the same code produced a descending list. The cleanup in [Files](../../src/files.ml) compared that list with an ascending directory listing and removed valid files when retrying an interrupted copy.

Use `NameMap.to_seq` to send the successful children in ascending order. The receiver checks that each successful child has exactly one match before installing a reused directory. Keep the [interrupted tree tests](../TESTING.md#live-interruptions) when changing either side of this operation.
