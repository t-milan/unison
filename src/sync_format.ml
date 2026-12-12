(* Shared by Update and Remote. Increment archive when the on-disk
   representation or name equivalence changes. Keep the archive header
   byte-for-byte stable within a format. See ADR-0013. *)
let archive = 25
let fingerprint = "BLAKE3"
let unicode = 16

let archiveHeader =
  Printf.sprintf "Unison archive format %d (%s, Unicode %d)"
    archive fingerprint unicode

(* Bump for incompatible synchronization semantics or required RPC
   commands even when the archive and RPC framing are unchanged. *)
let protocol = 1

let compatibility =
  Printf.sprintf "sync=%d archive=%d fingerprint=%s unicode=%d"
    protocol archive fingerprint unicode
