(* Unison file synchronizer: src/system/system_intf.ml *)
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

module type Core = sig

type fspath
val mfspath : fspath Umarshal.t
type dir_handle = { readdir : unit -> string; closedir : unit -> unit }

val symlink : ?to_dir:bool -> string -> fspath -> unit
val readlink : fspath -> string
val chown : fspath -> int -> int -> unit
val chmod : fspath -> int -> unit
val utimes : fspath -> float -> float -> unit
(* [set_times_perm f atime mtime perm] sets times (unless NaN) and the
   permission bits (unless [perm < 0]) like [utimes] + [chmod], then returns
   the [lstat] of [f]. Returns [None] when there is no faster way than those
   separate calls; the caller must then make them itself. *)
val set_times_perm :
  fspath -> float -> float -> int -> Unix.LargeFile.stats option
val unlink : fspath -> unit
val rmdir : fspath -> unit
val mkdir : fspath -> Unix.file_perm -> unit
val rename : fspath -> fspath -> unit
val stat : fspath -> Unix.LargeFile.stats
val lstat : fspath -> Unix.LargeFile.stats
val opendir : fspath -> dir_handle
(* Every entry of a directory, with its [lstat] result where the directory
   alone provides it, or None for the whole directory when this platform or
   file system offers no such listing. An entry without stats needs [lstat].
   Directory entries can lag behind a file that is open for writing, and
   behind changes made through another hard link. *)
val directory_stats :
  fspath -> (string * Unix.LargeFile.stats option) list option
val openfile :
  fspath -> Unix.open_flag list -> Unix.file_perm -> Unix.file_descr

(****)

val open_out_gen : open_flag list -> int -> fspath -> out_channel
val open_in_bin : fspath -> in_channel
val file_exists : fspath -> bool

(****)

(* [clone_path] does not raise exceptions. *)
val clone_path : fspath -> fspath -> bool
(* [clone_file] does not raise exceptions. *)
val clone_file : Unix.file_descr -> Unix.file_descr -> bool
(* [copy_file] updates destination file seek position if and only if
   writing succeeded, returning the number of bytes written. *)
val copy_file : Unix.file_descr -> Unix.file_descr -> int64 -> int -> int

(****)

val hasInodeNumbers : unit -> bool
val hasSymlink : unit -> bool

(* [hasCorrectCTime] is true when [stat] and [lstat] return the status change
 * time. This is commonly broken on Windows, where creation time (completely
 * unrelated to ctime; it is the birthtime) is returned instead. However, it
 * is possible to get the correct status change time on Windows, which is why
 * [hasCorrectCTime] can have a different value on different systems. *)
val hasCorrectCTime : bool

(****)

exception XattrNotSupported

val xattr_list : fspath -> (string * int) list
val xattr_get : fspath -> string -> string
val xattr_set : fspath -> string -> string -> unit
val xattr_remove : fspath -> string -> unit

(* [xattrUpdatesCTime] is true if changes to extended attributes update the
 * file ctime. This means that extended attribute changes can be quickly
 * detected by looking at ctime change. If file ctime is not updated then
 * xattrs have to be scanned every time to detect changes. *)
val xattrUpdatesCTime : bool

(****)

val acl_get_text : fspath -> string
val acl_set_text : fspath -> string -> unit

end

module type Full = sig

include Core with type fspath = string

val extendedPath : string -> fspath
(* Exclusive, pinned staging directory on UNC shares. None selects
   ordinary file staging. The caller must close the returned descriptor. *)
val windows_create_stage : fspath -> Unix.file_descr option
val windows_remove_stage : Unix.file_descr -> unit

(* Full Windows volume serial and file index, or None for a non-directory.
   Applies the same reparse point checks as lstat. *)
val windows_directory_id : fspath -> string option
(* Query the directory flag, not the volume's ability to support it. *)
val windows_case_sensitive : fspath -> bool
(* The local volume reports no seek penalty (an SSD). False when unknown. *)
val windows_no_seek_penalty : fspath -> bool
(* The [lstat] result for an open regular file. None on other platforms, for
   anything else and when unknown. The path may name another file by now. *)
val windows_file_stats : Unix.file_descr -> Unix.LargeFile.stats option
(* Per-scan physical disk number, only for a verified single local disk. *)
val windows_physical_disk : fspath -> int option
(* Mounted local drives with nonempty volume labels: letter, label, serial. *)
val windows_drive_labels : unit -> (char * string * int32) list
(* While waiting for read-only Windows directory or device queries, let
   the calling domain service cancellation. No callbacks on native workers. *)
val with_read_poll : (unit -> unit) -> (unit -> 'a) -> 'a
val windows_link_is_directory : fspath -> bool
(* Largest item that the volume's Recycle Bin takes, or -1 without one. *)
val windows_recycle_limit : fspath -> int64
(* Move an item to the Recycle Bin. (0, its place there), or an error code of
   win_recycle.c and an empty string. *)
val windows_recycle : fspath -> int32 * string

val putenv : string -> string -> unit
val getenv : string -> string
val argv : unit -> string array

val fspathToDebugString : fspath -> string

val open_in_gen : open_flag list -> int -> fspath -> in_channel

val link : fspath -> fspath -> unit
val chdir : fspath -> unit
val getcwd : unit -> fspath
val fsync_fd : Unix.file_descr -> unit
val fsync_out_channel : out_channel -> unit
val fsync_dir : fspath -> unit
val try_lock_fd : Unix.file_descr -> bool

val create_process :
  string -> string array ->
  Unix.file_descr -> Unix.file_descr -> Unix.file_descr -> int
val open_process_in : string -> in_channel
val open_process_args_in : string -> string array -> in_channel
val open_process_out : string -> out_channel
val open_process_full :
  string -> in_channel * out_channel * in_channel
val open_process_args_full :
  string -> string array -> in_channel * out_channel * in_channel
val process_in_pid : in_channel -> int
val process_out_pid : out_channel -> int
val process_full_pid : in_channel * out_channel * in_channel -> int
val close_process_in : in_channel -> Unix.process_status
val close_process_out : out_channel -> Unix.process_status
val close_process_full :
  in_channel * out_channel * in_channel -> Unix.process_status

type terminalStateFunctions =
  { defaultTerminal : unit -> unit; rawTerminal : unit -> unit;
    startReading : unit -> unit; stopReading : unit -> unit }
val terminalStateFunctions : unit -> terminalStateFunctions

val termVtCapable : Unix.file_descr -> bool

val has_stdout : info:string -> bool
val has_stderr : info:string -> bool

end
