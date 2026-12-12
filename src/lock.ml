(* Unison file synchronizer: src/lock.ml *)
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

(* Kernel-managed non-blocking OS advisory file locks (LockFileEx on Windows,
   flock on POSIX). Locks are automatically released by the OS if the holding
   process crashes or is killed, and work across all filesystem types. *)

let held : (string, Unix.file_descr) Hashtbl.t = Hashtbl.create 8
(* All domains must agree on process ownership. Keep the OS operation
   and registry change together, including close on release. *)
let mutex = Mutex.create ()

let is_held_by_self name = Mutex.protect mutex (fun () -> Hashtbl.mem held name)

let write_lock_metadata fd =
  try
    let host = try Unix.gethostname () with Unix.Unix_error _ -> "unknown" in
    let info = Printf.sprintf "pid=%d host=%s\n" (Unix.getpid ()) host in
    (* The newly opened descriptor is already at offset zero. *)
    (try Unix.ftruncate fd 0 with Unix.Unix_error _ -> ());
    ignore (Unix.write_substring fd info 0 (String.length info))
  with Unix.Unix_error _ -> ()

let acquire name =
  Util.convertUnixErrorsToTransient
    "Lock.acquire"
    (fun () -> Mutex.protect mutex (fun () ->
       if Hashtbl.mem held name then
         false
       else
         let fd =
           System.openfile name [Unix.O_RDWR; Unix.O_CREAT; Unix.O_CLOEXEC] 0o600
         in
         let locked =
           try System.try_lock_fd fd
           with e ->
             (try Unix.close fd with Unix.Unix_error _ -> ());
             raise e
         in
         if locked then begin
           write_lock_metadata fd;
           Hashtbl.replace held name fd;
           true
         end else begin
           (try Unix.close fd with Unix.Unix_error _ -> ());
           false
         end))

let release name = Mutex.protect mutex (fun () ->
  match Hashtbl.find_opt held name with
  | None -> ()
  | Some fd ->
      Hashtbl.remove held name;
      (* Keep the inode stable. Another process can acquire it as soon as we
         close, and unlinking it would let a third process lock a new file. *)
      (try Unix.close fd with Unix.Unix_error _ -> ()))

let is_locked name =
  Util.convertUnixErrorsToTransient
    "Lock.test"
    (fun () -> Mutex.protect mutex (fun () ->
       if Hashtbl.mem held name then
         true
       else if not (System.file_exists name) then
         false
       else
         try
           let fd =
             System.openfile name [Unix.O_RDWR; Unix.O_CLOEXEC] 0o600
           in
           let acquired =
             try System.try_lock_fd fd
             with e ->
               (try Unix.close fd with Unix.Unix_error _ -> ());
               raise e
           in
           (try Unix.close fd with Unix.Unix_error _ -> ());
           not acquired
         with
         | Unix.Unix_error (Unix.ENOENT, _, _) -> false
         | Unix.Unix_error (Unix.EACCES, _, _) -> true))
