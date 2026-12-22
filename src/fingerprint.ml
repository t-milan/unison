(* Unison file synchronizer: src/fingerprint.ml *)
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

(* NOTE: IF YOU CHANGE TYPE "FINGERPRINT", THE ARCHIVE FORMAT CHANGES;       *)
(* INCREMENT "UPDATE.ARCHIVEFORMAT"                                          *)
type t = string

let m = Umarshal.string

let of_blake3 (d : Blake3.t) : t = d
let to_raw_bytes (fp : t) : string = fp

let pseudo_prefix = "LEN"

let pseudo path len = pseudo_prefix ^ (Uutil.Filesize.toString len) ^ "@" ^
                      (Blake3.string (Path.toString path))

(* Real BLAKE3 fingerprints are always 32 bytes; pseudo fingerprints start with
   "LEN" and are always > 32 bytes ("LEN<len>@<32-byte-blake3>"). Checking length
   prevents the 1-in-2^24 false positive when a real digest begins with "LEN". *)
let ispseudo f = String.length f <> Blake3.digest_length && Util.startswith f pseudo_prefix

(* Assumes that (fspath, path) is a file and gives its ``digest '', that is  *)
(* a short string of cryptographic quality representing it.                  *)
let open_readonly f = Blake3.open_readonly (System.extendedPath (Fspath.toString f))

type observed = { since : float; stats : Unix.LargeFile.stats }

(* The time must be taken before the query. See [Fileinfo.unchanged]. *)
let observe fd =
  let since = Unix.gettimeofday () in
  Option.map (fun stats -> { since; stats }) (System.windows_file_stats fd)

let chunk_bytes = 4_194_304L

(* Reading exactly [length] bytes needs no further read to find the end.
   A file that grew no longer has the expected size when it is checked.
   Read to the end if the size is unknown or zero, as some special files
   report. *)
let read_file ?(length = 0L) ?(checkpoint = ignore) f =
  let fd = open_readonly f in
  Fun.protect
    ~finally:(fun () -> try Unix.close fd with Unix.Unix_error _ -> ())
    (fun () ->
      let st = Blake3.create () in
      let rec loop total =
        let left = Int64.sub length total in
        let want =
          if length > 0L && left < chunk_bytes then left else chunk_bytes in
        let n = Blake3.update_fd st fd want in
        let total = Int64.add total n in
        if n = want && total <> length then begin
          checkpoint ();
          loop total
        end
      in
      loop 0L;
      let fp = Blake3.finalize st in
      (fp, if length > 0L then observe fd else None))

let checked_read f read =
  Util.convertUnixErrorsToTransient ("digesting " ^ Fspath.toPrintString f) (fun () ->
      try read ()
      with Blake3.Io_timeout ->
        (* A storage timeout must stop propagation before any deletions. *)
        raise (Unix.Unix_error (Unix.ETIMEDOUT, "reading file", Fspath.toPrintString f)))

let observed_file ?length fspath path =
  let f = Fspath.concat fspath path in
  let last_status = ref 0. in
  let progress () =
    let now = Unix.gettimeofday () in
    if now -. !last_status >= 0.05 || now < !last_status then begin
      last_status := now;
      if not !Trace.runningasserver then Uutil.showUpdateStatus (Path.toString path)
    end;
    Abort.checkAll ()
  in
  let observed = ref None in
  let fp =
    checked_read f (fun () ->
        Paired_read.read ~progress (fun checkpoint ->
            let fp, after = read_file ?length ~checkpoint f in
            observed := after;
            fp)) in
  (fp, !observed)

let file fspath path = fst (observed_file fspath path)

(* Only raw file reads run on other domains. In particular error conversion
   can log or stop a scan for a storage failure and belongs to the caller. *)
type job = {
  file : Fspath.t;
  length : int64;
  mutable result : (t * observed option, exn) result option;
}

type pool = {
  lock : Mutex.t;
  ready : Condition.t;
  finished : Condition.t;
  queue : job Queue.t;
  mutable stopping : bool;
  mutable workers : unit Domain.t list;
}

let rec work pool =
  let job = Mutex.protect pool.lock (fun () ->
      while Queue.is_empty pool.queue && not pool.stopping do
        Condition.wait pool.ready pool.lock
      done;
      Queue.take_opt pool.queue)
  in
  match job with
  | None -> ()
  | Some job ->
      let result = try Ok (read_file ~length:job.length job.file) with e -> Error e in
      Mutex.protect pool.lock (fun () ->
          job.result <- Some result;
          Condition.signal pool.finished);
      work pool

let with_pool f =
  let pool = {
    lock = Mutex.create (); ready = Condition.create (); finished = Condition.create ();
    queue = Queue.create (); stopping = false; workers = [];
  } in
  Fun.protect (fun () -> f pool) ~finally:(fun () ->
      Mutex.protect pool.lock (fun () ->
          pool.stopping <- true;
          Queue.clear pool.queue;
          Condition.broadcast pool.ready);
      List.iter Domain.join pool.workers)

let submit pool ?(length = 0L) fspath path =
  (* No domains on unchanged scans. Keep them for the whole replica once
     started, including across directory boundaries. *)
  if pool.workers = [] then
    for _ = 1 to min 4 (Domain.recommended_domain_count ()) do
      let worker = Domain.spawn (fun () -> work pool) in
      pool.workers <- worker :: pool.workers
    done;
  let job = { file = Fspath.concat fspath path; length; result = None } in
  Mutex.protect pool.lock (fun () ->
      Queue.add job pool.queue;
      Condition.signal pool.ready);
  fun () ->
    let observed = ref None in
    let fp = checked_read job.file (fun () ->
        (* If an SSD window has outstanding work, let the other root
           advance while we wait. Never consume a result out of order. *)
        Paired_read.read ~progress:ignore (fun _ ->
            Mutex.protect pool.lock (fun () ->
                while job.result = None do Condition.wait pool.finished pool.lock done;
                match Option.get job.result with
                | Ok (fp, after) -> observed := after; fp
                | Error e -> raise e))) in
    (fp, !observed)

let maxLength = Uutil.Filesize.ofInt max_int
let subfile path offset len =
  if len > maxLength then
    raise (Util.Transient
             (Format.sprintf "File '%s' too big for fingerprinting"
                (Fspath.toPrintString path)));
  checked_read path
    (fun () ->
       (* On Windows, Unix.LargeFile.lseek can position this descriptor
          beyond EOF even for offset zero. Use the same channel seek as
          the transfer code. No buffered reads precede the direct hash. *)
       let ch = Fs.open_in_bin path in
       Fun.protect
         ~finally:(fun () -> close_in_noerr ch)
         (fun () ->
           if offset <> 0L then LargeFile.seek_in ch offset;
           try Blake3.fd (Unix.descr_of_in_channel ch) (Uutil.Filesize.toInt64 len)
           with End_of_file ->
             raise (Util.Transient
                      (Format.sprintf
                         "Error in digesting subfile '%s': truncated file"
                         (Fspath.toPrintString path)))))

let int2hexa quartet =
  if quartet < 10 then
    (char_of_int ((int_of_char '0') + quartet))
  else char_of_int ((int_of_char 'a') + quartet - 10)

let hexaCode theChar =
  let intCode = int_of_char theChar in
  let first = intCode / 16 in
  let second = intCode mod 16 in
  (int2hexa first, int2hexa second)

let toString md5 =
  if ispseudo md5 then md5 else begin
    let length = String.length md5 in
    let string = Bytes.create (length * 2) in
    for i=0 to (length - 1) do
      let c1, c2 =  hexaCode (md5.[i]) in
      Bytes.set string (2*i) c1;
      Bytes.set string (2*i + 1) c2;
    done;
    Bytes.to_string string
  end

let dummy = ""

let hash d =
  let l = String.length d in
  if l = 0 then
    1234577
  else begin
    assert (l >= 3);
    Char.code (String.unsafe_get d 0) +
    (Char.code (String.unsafe_get d 1) lsl 8) +
    (Char.code (String.unsafe_get d 2) lsl 16)
  end

let equal (d : string) d' = d = d'
