(* Unison file synchronizer: src/system/system_win.ml *)
(* Copyright 1999-2020, Benjamin C. Pierce

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
*)

(*XXXX

- Use SetConsoleOutputCP/SetConsoleCP in text mode ???
http://www.codeproject.com/KB/cpp/unicode_console_output.aspx?display=Print

*)

include System_generic

(****)

let fixPath f = String.map (function '/' -> '\\' | c -> c) f

let is_ascii_alpha c =
  (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')

let is_sep c = c = '/' || c = '\\'

let prefixAndFixPath prefix f src_ofs =
  let plen = String.length prefix in
  let flen = String.length f - src_ofs in
  let b = Bytes.create (plen + flen) in
  Bytes.blit_string prefix 0 b 0 plen;
  for i = 0 to flen - 1 do
    let c = String.unsafe_get f (src_ofs + i) in
    Bytes.unsafe_set b (plen + i) (if c = '/' then '\\' else c)
  done;
  Bytes.unsafe_to_string b

let winUncRe =
  Re.compile (Re.whole_string (Re.Posix.re ~opts:[`NoSub] "[/\\][/\\][^?/\\]+[/\\][^/\\]+[/\\].*"))

let extendedPath f =
  let len = String.length f in
  if len >= 3 && is_ascii_alpha (String.unsafe_get f 0)
     && String.unsafe_get f 1 = ':' && is_sep (String.unsafe_get f 2) then
    prefixAndFixPath "\\\\?\\" f 0
  else if len >= 5 && String.unsafe_get f 0 = '/' && String.unsafe_get f 1 = '/'
          && String.unsafe_get f 2 = '?' && String.unsafe_get f 3 = '/' then
    fixPath f
  else if len >= 6 && is_sep (String.unsafe_get f 0) && is_sep (String.unsafe_get f 1)
          && String.unsafe_get f 2 <> '?' && not (is_sep (String.unsafe_get f 2))
          && Re.execp winUncRe f then
    prefixAndFixPath "\\\\?\\UNC" f 1
  else
    f

(****)

let sys_error e =
  match e with
    Unix.Unix_error (err, _, "") ->
      raise (Sys_error (Unix.error_message err))
  | Unix.Unix_error (err, _, s) ->
      raise (Sys_error (Format.sprintf "%s: %s" s (Unix.error_message err)))
  | _ ->
      raise e

(****)

external stat_impl : string -> bool -> Unix.LargeFile.stats = "win_stat"
external windows_create_stage : string -> Unix.file_descr option = "win_create_stage"
external windows_remove_stage : Unix.file_descr -> unit = "win_remove_stage"
let read_poll = Domain.DLS.new_key (fun () -> ignore)
let with_read_poll poll f =
  let previous = Domain.DLS.get read_poll in
  Domain.DLS.set read_poll poll;
  Fun.protect ~finally:(fun () -> Domain.DLS.set read_poll previous) f

external directory_id : string -> (unit -> unit) -> bool * string option = "win_directory_id"
external windows_link_is_directory : string -> bool = "win_link_is_directory"
external case_sensitive : string -> (unit -> unit) -> bool = "win_case_sensitive"
external no_seek_penalty : string -> (unit -> unit) -> bool = "win_no_seek_penalty"
let windows_case_sensitive path = case_sensitive path (Domain.DLS.get read_poll)
let windows_no_seek_penalty path = no_seek_penalty path (Domain.DLS.get read_poll)
external windows_file_stats : Unix.file_descr -> Unix.LargeFile.stats option =
  "win_file_stats"
external physical_disk : string -> (unit -> unit) -> int option = "win_physical_disk"
external drive_labels : (unit -> unit) -> (char * string * int32) list = "win_drive_labels"
external recycle_limit : string -> (unit -> unit) -> int64 = "win_recycle_limit"
let windows_recycle_limit path = recycle_limit path (Domain.DLS.get read_poll)
external recycle : string -> string -> int32 * string = "win_recycle"
let windows_recycle path =
  (* The shell doesn't take the literal form of a path *)
  let from n = String.sub path n (String.length path - n) in
  let shell =
    if String.starts_with ~prefix:"\\\\?\\UNC\\" path then "\\\\" ^ from 8
    else if String.starts_with ~prefix:"\\\\?\\" path then from 4
    else path in
  recycle shell path
let windows_drive_labels () = drive_labels (Domain.DLS.get read_poll)
let windows_physical_disk path =
  let path = extendedPath path in
  (* Never try to establish disk identity for a UNC or device namespace. *)
  if String.length path >= 7 && String.starts_with ~prefix:"\\\\?\\" path &&
     is_ascii_alpha path.[4] && path.[5] = ':' && path.[6] = '\\'
  then physical_disk path (Domain.DLS.get read_poll)
  else None
let stat f = stat_impl f false
let lstat f = stat_impl f true

let windows_directory_id path =
  let reparse, id = directory_id path (Domain.DLS.get read_poll) in
  (* Preserve lstat's tag checks and distinction between a directory link
     and a directory. Never accept a link's own file index as a root ID. *)
  if reparse && (lstat path).Unix.LargeFile.st_kind <> S_DIR then None else id

external set_times_perm :
  string -> float -> float -> int -> Unix.LargeFile.stats option
  = "win_set_times_perm"

let rename f1 f2 =
  let rename_with_readonly_fix () =
    (* If the target exists and is a read-only file/symlink then the rename
       will fail (this might get fixed in OCaml 5.6 or some later version)
       with EACCESS (on NTFS, ReFS) or EEXIST (on (ex)FAT). To make renaming
       more POSIX-like, strip the read-only attribute and try again. *)
    try
      Unix.rename f1 f2
    with
    | (Unix.Unix_error ((Unix.EACCES | Unix.EEXIST), _, _)) as e ->
        let origbt = Printexc.get_raw_backtrace () in
        let st =
          try
            lstat f2
          with Unix.Unix_error _ ->
            Printexc.raise_with_backtrace e origbt
        in
        if st.st_perm land 0o200 <> 0 ||
            (st.st_kind <> S_REG && st.st_kind <> S_LNK) then
          Printexc.raise_with_backtrace e origbt
        else begin
          begin
            try
              Unix.chmod f2 (st.st_perm lor 0o200)
            with Unix.Unix_error _ ->
              Printexc.raise_with_backtrace e origbt
          end;
          begin
            try
              Unix.rename f1 f2
            with Unix.Unix_error _ as e2 ->
              let origbt2 = Printexc.get_raw_backtrace () in
              begin
                try Unix.chmod f2 st.st_perm with Unix.Unix_error _ -> ()
              end;
              Printexc.raise_with_backtrace e2 origbt2
          end
        end
  in
  (* Comment from original C stub implementation:
     Windows Unicode API: when a file cannot be renamed due to a sharing
     violation error or an access denied error, retry for up to 1 second,
     in case the file is temporarily opened by an indexer or an anti-virus. *)
  let rec ren_aux delay =
    try
      rename_with_readonly_fix ()
    with
    | Unix.Unix_error ((Unix.EACCES | Unix.EUNKNOWNERR (-32)), _, _) when delay < 1. ->
                                       (* ERROR_SHARING_VIOLATION *)
        Unix.sleepf delay;
        ren_aux (delay *. 2.)
  in
  ren_aux 0.01

let chown _ _ _ = raise (Unix.Unix_error (Unix.ENOSYS, "chown", ""))

(* TODO: O_APPEND in [Unix.openfile] for Windows was fixed in OCaml 5.3.
   Remove the entire [openfile] definition below once the minimum supported
   compiler version is >= 5.3.
   Note: at the time of adding this comment, there is actually no code calling
   [openfile] with O_APPEND. *)
let openfile f flags perm =
  let fd = Unix.openfile f flags perm in
  (* Comment from original C stub implementation:
     Windows: implement somewhat the O_APPEND flag, so that appending
     lines to a profile (ignored files, for instance) works instead of
     overwriting the beginning of the file (the file pointer is moved to
     the end when the file is opened, rather that each time something is
     written, which is good enough here) *)
  if List.mem Unix.O_APPEND flags then
    ignore (Unix.LargeFile.lseek fd 0L Unix.SEEK_END);
  fd

let readlink f =
  (* Windows apparently mangles the link values if the value is an absolute
     path. With [readlink] you're not getting back the same value you set
     with [symlink] (except if it was a relative path). It's not clear if
     this happens always or under certain circumstances only.

     It's unclear how this mangling works, but it appears to convert the link
     value to an NT namespace path under the \?? directory (with \DosDevices
     being a symlink to it?). For regular DOS paths with a drive letter, this
     is usually ok in terms of nearly-preserving the original link value, as it
     only adds the \??\ prefix. For \\server\share\ network paths, it changes
     the prefix to \??\UNC\server\share\.

     https://docs.microsoft.com/en-us/windows-hardware/drivers/kernel/introduction-to-ms-dos-device-names
     https://docs.microsoft.com/en-us/windows-hardware/drivers/kernel/object-directories
     https://docs.microsoft.com/en-us/windows-hardware/drivers/kernel/object-names

     This conversion happens to all(?) absolute paths to targets, whether they
     were originally in the common DOS format, UNC, or already in Win32 file
     namespace format (with \\?\ prefix).

     Since we don't know what was the link value set by [symlink], we do as
     little modification as possible to the output of [readlink]. This means
     changing the prefix to \\?\ (because that's at least somewhat known to
     user-space and something we can deal with) and hoping that the resulting
     path is correct.  Without this change the path will be rejected by some
     (all?) filesystem syscalls. *)
  let l = Unix.readlink f in
  let len = String.length l in
  if len > 3 && l.[0] = '\\' && l.[1] = '?' && l.[2] = '?' && l.[3] = '\\' then
    "\\\\?\\" ^ (String.sub l 4 (len - 4))
  else l

external long_name : string -> string = "win_long_path_name"
let getcwd () =
  try
    (* Normalize the path *)
    let s = long_name (Sys.getcwd ()) in
    (* Convert the drive letter to uppercase *)
    match s.[0] with
    | 'a' .. 'z' -> String.capitalize_ascii s
    | _ -> s
  with e -> sys_error e

let badFileRe =
  Re.compile (Re.whole_string (Re.Posix.re ~opts:[`NoSub] ".*[?*].*"))
let winFileNsPathRe2 =
  Re.compile (Re.whole_string (Re.Posix.re ~opts:[`NoSub] "[/\\][/\\][?][/\\].+"))

external list_directory : string -> string -> (unit -> unit) -> string list = "win_list_directory"

let opendir d =
  (* Windows uses wildcards to retrieve the list of files in a directory.
     It is not possible to list files in a directory when the path name
     itself contains the wildcards "*" or "?". *)
  let d' = if Re.execp winFileNsPathRe2 d then String.sub d 4 (String.length d - 4) else d in
  if Re.execp badFileRe d' then
    raise (Unix.Unix_error (Unix.ENOENT, "opendir", d));
  (* Unix.opendir would also read 8.3 names; see win_list_directory. *)
  let remaining =
    match list_directory d (Filename.concat d "*.*") (Domain.DLS.get read_poll) with
    | names -> ref (Ok (List.rev names))
    | exception Unix.Unix_error (Unix.ENOENT, "empty wildcard match", _) ->
        (* Some filesystems return FILE_NOT_FOUND for an empty wildcard
           match. Confirm that the directory itself still exists. *)
        let e = Unix.Unix_error (Unix.ENOENT, "opendir", d) in
        (match stat d with
         | st when st.Unix.LargeFile.st_kind = Unix.S_DIR -> ref (Ok [])
         | exception Unix.Unix_error ((Unix.ENOENT | Unix.ENOTDIR), _, _) -> raise e
         | _ -> raise e)
    | exception (Unix.Unix_error (_, "readdir", _) as e) -> ref (Error e)
  in
  { System_generic.readdir = (fun () ->
      match !remaining with
      | Ok (name :: rest) -> remaining := Ok rest; name
      | Ok [] -> raise End_of_file
      | Error e -> raise e);
    closedir = (fun () -> remaining := Ok []) }

external directory_stats_impl :
  string -> (unit -> unit) -> (string * Unix.LargeFile.stats option) list option
  = "win_directory_stats"

let directory_stats d =
  let d' = if Re.execp winFileNsPathRe2 d then String.sub d 4 (String.length d - 4) else d in
  (* Leave opendir's error for a name with wildcards. *)
  if Re.execp badFileRe d' then None else directory_stats_impl d (Domain.DLS.get read_poll)

(****)

external hasCorrectCTime_impl : unit -> bool = "win_has_correct_ctime"

let hasCorrectCTime = hasCorrectCTime_impl ()

(****)

type fdopt = Unix.file_descr option
external initConsole : unit -> fdopt * fdopt * fdopt = "win_init_console"
external getConsoleMode : unit -> int = "win_get_console_mode"
external setConsoleMode : int -> unit = "win_set_console_mode"
external getConsoleOutputCP : unit -> int = "win_get_console_output_cp"
external setConsoleOutputCP : int -> unit = "win_set_console_output_cp"

external termVtCapable : Unix.file_descr -> bool = "win_vt_capable"
(* [termVtCapable] is for _output_ file descriptors. *)

let terminalStateFunctions () =
  (* First, allocate a console in case we don't already have one.
     Unix.stdin/out/err have bogus handles if they weren't redirected by
     the user and there was no console at startup. We must restore them
     if a console was allocated. The fd numbers for the handles are
     hardcoded as 0, 1, 2, and must be redirected as well because these
     fds are not restored automatically by Windows. The stdin/out/err
     channels in Stdlib do not need to be restored separately because
     they operate by same hardcoded fd numbers, which will be restored
     when Unix.stdin/out/err are restored.*)
  let redirect (in', out', err') =
    let safe_redirect fd1' fd2 =
      match fd1' with Some fd1 -> Unix.dup2 fd1 fd2 | None -> ()
    in
    safe_redirect in' Unix.stdin;
    safe_redirect out' Unix.stdout;
    safe_redirect err' Unix.stderr
    (* in', out', err' must not be closed after dup2 because they are set as
       the std handles in Win32 API and something might break when they are
       closed (in fact, most everything that does not use hardcoded fd numbers
       0, 1, 2, which are the ones restored by these redirections). *)
  in
  let () = redirect (initConsole ()) in
  let oldstate = getConsoleMode () in
  let oldcp = getConsoleOutputCP () in
  (* 0x200 = ENABLE_VIRTUAL_TERMINAL_INPUT *)
  let vtin = if termVtCapable Unix.stdout then 0x200 else 0x0 in
  (* Ctrl-C does not interrupt a call to ReadFile when
     ENABLE_LINE_INPUT is not set, so we handle Ctr-C
     as a character when reading from the console.
     We still want Ctrl-C to generate an exception when not reading
     from the console in order to be able to interrupt Unison at any
     time.  *)
  { defaultTerminal = (fun () -> setConsoleMode oldstate;
                                 setConsoleOutputCP oldcp);
    rawTerminal = (fun () -> setConsoleMode 0x19; setConsoleOutputCP 65001);
    startReading = (fun () -> setConsoleMode (0x18 lor vtin));
    stopReading = (fun () -> setConsoleMode 0x19) }

external has_stdout : info:string -> bool = "win_hasconsole_gui_stdout"
external has_stderr : info:string -> bool = "win_hasconsole_gui_stderr"
