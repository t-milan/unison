(* Unison file synchronizer: src/abort.ml *)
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

let debug = Trace.debug "abort"

(****)

let maxerrors =
  Prefs.createInt "maxerrors" 1
    ~category:(`Advanced `General)
    "maximum number of errors before a directory transfer is aborted"
    "This preference controls after how many errors Unison aborts a \
     directory transfer.  Setting it to a large number allows Unison \
     to transfer most of a directory even when some files fail to be \
     copied.  The default is 1.  If the preference is set too high, \
     Unison may take a long time to abort in case of repeated \
     failures (for instance, when the disk is full)."

(****)

module State = struct
  type t = {
    mu : Mutex.t;
    files : (Uutil.File.t, int ref) Hashtbl.t;
    abortAll : bool Atomic.t;
  }

  let create () = {
    mu = Mutex.create ();
    files = Hashtbl.create 17;
    abortAll = Atomic.make false;
  }

  let key : t Domain.DLS.key = Domain.DLS.new_key create
  let current () = Domain.DLS.get key

  let with_state st f =
    let prev = Domain.DLS.get key in
    Domain.DLS.set key st;
    Fun.protect ~finally:(fun () -> Domain.DLS.set key prev) f

  let reset st =
    Mutex.lock st.mu;
    Hashtbl.clear st.files;
    Mutex.unlock st.mu;
    Atomic.set st.abortAll false
end

let errorCount id =
  let st = State.current () in
  Mutex.lock st.mu;
  let n = match Hashtbl.find_opt st.files id with Some c -> !c | None -> 0 in
  Mutex.unlock st.mu;
  n

let bumpErrorCount id =
  let st = State.current () in
  Mutex.lock st.mu;
  let c =
    match Hashtbl.find_opt st.files id with
    | Some c -> c
    | None ->
        let c = ref 0 in
        Hashtbl.add st.files id c;
        c
  in
  incr c;
  Mutex.unlock st.mu

(****)

let reset () = State.reset (State.current ())

(****)

let file id =
  debug (fun() -> Util.msg "Aborting line %s\n" (Uutil.File.toString id));
  bumpErrorCount id

let all () = Atomic.set (State.current ()).abortAll true

let forget id =
  let st = State.current () in
  Mutex.lock st.mu;
  Hashtbl.remove st.files id;
  Mutex.unlock st.mu

(****)

let isAll () = Atomic.get (State.current ()).abortAll

let checkAll () =
  if isAll () then raise (Util.Transient "Aborted by user request")

let check id =
  debug (fun() -> Util.msg "Checking line %s\n" (Uutil.File.toString id));
  checkAll ();
  if errorCount id >= Prefs.read maxerrors then begin
    debug (fun() ->
      Util.msg "Abort failure for line %s\n" (Uutil.File.toString id));
    raise (Util.Transient "Aborted")
  end

let testException e =
  (e = Util.Transient "Aborted") ||
  (e = Util.Transient "Aborted by user request")
