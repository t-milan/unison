(* Unison file synchronizer: src/unicode.mli *)
(* Copyright 1999-2020, Benjamin C. Pierce (see COPYING for details) *)

exception Invalid

(* Unicode Standard version of the compiled normalization and case-folding tables. *)
val unicode_version : string

(* Case-insensitive comparison (Unicode NFD + Simple Case Folding, U+0000..U+10FFFF). *)
val case_insensitive_compare : string -> string -> int

(* Corresponding normalization (NFD + Simple Case Folding). *)
val normalize : string -> string

(* Case-sensitive comparison up to canonical equivalence (NFD, U+0000..U+10FFFF). *)
val case_sensitive_compare : string -> string -> int

(* Canonical decomposition (UAX #15 NFD, full scalar space including Hangul & non-BMP). *)
val decompose : string -> string

(* Canonical composition (UAX #15 NFC, full scalar space including Hangul & non-BMP). *)
val compose : string -> string

(* Convert to and from a null-terminated little-endian UTF-16 string *)
(* Do not fail on isolated surrogate but rather generate ill-formed
   UTF-8 characters, so that the conversion never fails. *)
val to_utf_16 : string -> string
val from_utf_16 : string -> string

(* Convert to and from a null-terminated little-endian UTF-16 string *)
(* Invalid NTFS characters are mapped to characters in the unicode
   private use area *)
(* FIX: not correct at the moment: should deal properly with paths such as
   //?/foo/   c:\foo\bar   ... *)
val to_utf_16_filename : string -> string
val from_utf_16_filename : string -> string

(* Check whether the string contains only well-formed UTF-8 characters *)
val check_utf_8 : string -> bool

(* Convert a string to UTF-8 by keeping all UTF-8 characters unchanged
   and considering all other characters as ISO 8859-1 characters *)
val protect : string -> string
