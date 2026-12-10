(* Unison file synchronizer: src/fswatch.ml *)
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

(*
Protocol description
====================

  The file monitoring process receives commands from stdin and
  responds to stdout. Commands and responds are single lines composed
  of an identifier followed by a single space and a space separated
  list of arguments. Arguments are percent-encoded. At the minimum,
  spaces and newlines must be escaped. The two processes should accept
  any other escaped character.

  Unison and the child process starts by indicating the protocol
  version they support.  At the moment, they should just output the
  line 'VERSION 1'.

  Debugging is enabled by the 'DEBUG' command.

  At any time, the child process can signal an error by sending an
  "ERROR msg" message.

  When Unison start scanning a part of the replica, it emits command:
  'START hash fspath path', thus indicating the archive hash (that
  uniquely determines the replica) the replica's fspath and the path
  where the scanning process starts. The child process should start
  monitoring this location, then acknowledge the command by sending an
  'OK' response.
  When Unison starts scanning a directory, it emits the command
  'DIR path1', where 'path1' is relative to the path given by the
  START command (the location of the directory can be obtained by
  concatenation of 'fspath', 'path', and 'path1'). The child process
  should then start monitoring the directory, before sending an 'OK'
  response.
  When Unison encounters a followed link, it emits the command
  'LINK path1'. The child process is expected to start monitoring
  the link target before replying by 'OK'.
  Unison signals that it is done scanning the part of the replica
  described by the START process by emitting the 'DONE' command. The
  child process should not respond to this command.

  Unison can ask for a list of paths containing changes in a given
  replica by sending the 'CHANGES hash' command. The child process
  responds by a sequence of 'RECURSIVE path' responses, followed by a
  'DONE' response. These paths should be relative to the replica
  'fspath'. The child process will not have to report this changes any
  more: it can consider that Unison has taken this information into
  account once and for all. Thus, it is expected to thereafter report
  only further changes.

  Unison can wait for changes in a replica by emitting a 'WAIT hash'
  command. It can watch several replicas by sending a series of these
  commands. The child process is expected to respond once, by a
  'CHANGE hash1 ... hash2' response that lists the changed replicas
  among those included in a 'WAIT' command, when changes are
  available. It should cancel pending waits when any other command is
  received.

  Finally, the command 'RESET hash' tells the child process to stop
  watching the given replica. In particular, it can discard any
  pending change information for this replica.
*)

let debug = Util.debug "fswatch"
let debugverbose = Trace.debug "fswatch+"

let rec really_write_substring o s pos len =
  if len <= 0 then ()
  else
    let l =
      try Unix.write_substring o s pos len
      with Unix.Unix_error (Unix.EINTR, _, _) -> 0
    in
    really_write_substring o s (pos + l) (len - l)

let split_on_space s =
  try
    let i = String.index s ' ' in
    (String.sub s 0 i,
     String.sub s (i + 1) (String.length s - i - 1))
  with Not_found ->
    (s, "")

let disallowed_char c =
  match c with
    'A'..'Z' | 'a'..'z' | '0'..'9' | '-' | '_' | '.' | '~'
  | '!' | '*' | '\'' | '(' | ')' | ';' | ':' | '@' | '&'
  | '=' | '+' | '$' | ',' | '/' | '?' | '#' | '[' | ']' ->
    false
  | _ ->
    true

let quote s =
  let l = String.length s in
  let n = ref 0 in
  for i = 0 to l - 1 do if disallowed_char s.[i] then incr n done;
  if !n = 0 then s else begin
    let q = Bytes.create (l + 2 * !n) in
    let j = ref 0 in
    let hex = "0123456789ABCDEF" in
    for i = 0 to l - 1 do
      let c = s.[i] in
      if disallowed_char s.[i] then begin
        Bytes.set q !j '%';
        Bytes.set q (!j + 1) hex.[Char.code c lsr 4];
        Bytes.set q (!j + 2) hex.[Char.code c land 15];
        j := !j + 3
      end else begin
        Bytes.set q !j c;
        incr j
      end
    done;
    Bytes.to_string q
  end

let unquote s =
  let l = String.length s in
  let n = ref 0 in
  for i = 0 to l - 1 do if s.[i] = '%' then incr n done;
  if !n = 0 then s else begin
    let hex_char c =
      match c with
        '0'..'9' -> Char.code c - Char.code '0'
      | 'a'..'f' -> Char.code c - Char.code 'a' + 10
      | 'A'..'F' -> Char.code c - Char.code 'A' + 10
      | _        -> invalid_arg "unquote"
    in
    let u = Bytes.create (l - 2 * !n) in
    let j = ref 0 in
    for i = 0 to l - 2 * !n - 1 do
      let c = s.[!j] in
      if c = '%' then begin
        Bytes.set u i (Char.chr ((hex_char s.[!j + 1]) lsl 4 + hex_char s.[!j + 2]));
        j := !j + 3
      end else begin
        Bytes.set u i c;
        incr j
      end
    done;
    Bytes.to_string u
  end

(****)

let useWatcher =
  Prefs.createBool "watch" false
    ~category:(`Advanced `General)
    "when set, use a file watcher process to detect changes"
    "Unison uses a file watcher process, when available, to detect filesystem \
     changes; this is used to speed up update detection. Setting this flag to \
     false disables the use of this process."

let printf o fmt =
  Printf.ksprintf
    (fun s ->
       debugverbose (fun () -> Util.msg "<< %s" s);
       Util.convertUnixErrorsToFatal
         "sending command to filesystem watcher"
         (fun () -> really_write_substring o s 0 (String.length s)))
    fmt

let read_line_blocking i =
  let b = Buffer.create 160 in
  let buf = Bytes.create 160 in
  let start = ref 0 in
  let last = ref 0 in
  let rec read () =
    if !start = !last then begin
      let rec do_read () =
        try Unix.read i buf 0 160
        with Unix.Unix_error (Unix.EINTR, _, _) -> do_read ()
      in
      let l = do_read () in
      if l = 0 then
        raise (Util.Fatal "Filesystem watcher died unexpectively");
      start := 0; last := l
    end;
    try
      let idx = Bytes.index_from buf !start '\n' in
      if idx >= !last then raise Not_found;
      Buffer.add_subbytes b buf !start (idx - !start);
      start := idx + 1;
      let s = Buffer.contents b in
      Buffer.clear b;
      debugverbose (fun() -> Util.msg ">> %s\n" s);
      s
    with Not_found ->
      Buffer.add_subbytes b buf !start (!last - !start);
      start := 0; last := 0;
      read ()
  in
  read

(****)

let path =
    try
       Str.split (Str.regexp (if Sys.win32 then ";" else ":"))
         (Sys.getenv "PATH")
     with Not_found ->
       []

let search_in_path ?(path = path) name =
  Filename.concat
    (List.find (fun dir ->
       let p = Filename.concat dir name in
       let found = System.file_exists p in
       debug (fun () -> Util.msg "'%s' ...%s\n" p
         (match found with true -> "found" | false -> "not found"));
       found)
    path)
    name

let exec_path = [Sys.executable_name]
(*
  try
    (* Linux *)
    [System.fspathFromString (Unix.readlink "/proc/self/exe")]
  with Unix.Unix_error _ | Invalid_argument _ ->
    let name = (System.argv ()).(0) in
    if not (Filename.is_relative name) then
      [System.fspathFromString name]
    else if Filename.is_implicit name then
      try
        [search_in_path name]
      with Not_found ->
        []
    else
      [System.fspathConcat (System.getcwd ()) name]
*)

let exec_dir = List.map Filename.dirname exec_path

let watcher =
  lazy
    (let suffix = if Sys.win32 || Sys.cygwin then ".exe" else "" in
     debug (fun () -> Util.msg "File monitoring helper program...\n");
       (try
          search_in_path ~path:(exec_dir @ path)
            ("unison-fsmonitor-" ^ Uutil.myMajorVersion ^ suffix)
        with Not_found ->
          search_in_path ~path:(exec_dir @ path)
            ("unison-fsmonitor" ^ suffix)))

type 'a exn_option = Value of 'a | Exn of exn | Nothing

type conn =
  { output : Unix.file_descr;
    pid : int;
    mu : Mutex.t;
    has_line : Condition.t;
    line_read : Condition.t;
    mutable last_line : string exn_option;
    mutable change_waiters : unit Lwt.u list;
    mutable changes_notif : Lwt_unix.notification option;
    mutable closed : bool }

let conn = ref None

let safeTerm pid =
  try ignore (Terminal.safe_waitpid pid) with Unix.Unix_error _ -> ()

let safeClose fd = try Unix.close fd with Unix.Unix_error _ -> ()

let currentConnection () =
  match !conn with
    Some c -> c
  | None   -> raise (Util.Fatal ("File monitoring helper program not running"))

let closeConnection () =
  match !conn with
  | Some c ->
      conn := None;
      Mutex.lock c.mu;
      c.closed <- true;
      Condition.broadcast c.line_read;
      Condition.broadcast c.has_line;
      let notif = c.changes_notif in
      c.changes_notif <- None;
      Mutex.unlock c.mu;
      (match notif with Some n -> Lwt_unix.stop_notification n | None -> ());
      safeClose c.output;
      safeTerm c.pid
  | None   -> ()

let connected () = !conn <> None

let notifyChanges c =
  Mutex.lock c.mu;
  let notif = c.changes_notif in
  Mutex.unlock c.mu;
  match notif with
  | Some n -> Lwt_unix.send_notification n
  | None -> ()

let startProcess () =
  try
    let w = Lazy.force watcher in
    let (i1, o1) = Unix.pipe ~cloexec:true () in
    let (i2, o2) = Unix.pipe ~cloexec:true () in
    let pid = Util.convertUnixErrorsToFatal "starting filesystem watcher"
      (fun () -> System.create_process w [|w|] i1 o2 Unix.stderr) in
    Unix.close i1; Unix.close o2;
    let c =
      { output = o1;
        pid;
        mu = Mutex.create ();
        has_line = Condition.create ();
        line_read = Condition.create ();
        last_line = Nothing;
        change_waiters = [];
        changes_notif = None;
        closed = false }
    in
    let notif =
      Lwt_unix.make_notification (fun () ->
        Mutex.lock c.mu;
        let wl = c.change_waiters in
        c.change_waiters <- [];
        Mutex.unlock c.mu;
        List.iter (fun u -> Lwt.wakeup_later u ()) wl)
    in
    c.changes_notif <- Some notif;
    conn := Some c;
    let read_line = read_line_blocking i2 in
    let rec reader_loop () =
      let l = read_line () in
      notifyChanges c;
      if fst (split_on_space l) = "CHANGES" then
        reader_loop ()
      else begin
        Mutex.lock c.mu;
        c.last_line <- Value l;
        Condition.broadcast c.has_line;
        while c.last_line <> Nothing && not c.closed do
          Condition.wait c.line_read c.mu
        done;
        let closed = c.closed in
        Mutex.unlock c.mu;
        if not closed then reader_loop ()
      end
    in
    ignore
      (Thread.create
         (fun () ->
            try reader_loop ()
            with e ->
              Mutex.lock c.mu;
              c.last_line <- Exn e;
              Condition.broadcast c.has_line;
              Mutex.unlock c.mu;
              notifyChanges c;
              safeClose i2)
         ());
    true
  with Not_found ->
    false

let emitCmd fmt =
  let c = currentConnection () in
  try
    printf c.output fmt
  with e ->
    closeConnection ();
    raise e

let readLine () =
  let c = currentConnection () in
  Mutex.lock c.mu;
  while c.last_line = Nothing && not c.closed do
    Condition.wait c.has_line c.mu
  done;
  let res = c.last_line in
  begin match res with
  | Value _ ->
      c.last_line <- Nothing;
      Condition.signal c.line_read
  | Exn _ | Nothing -> ()
  end;
  Mutex.unlock c.mu;
  match res with
  | Value l -> l
  | Exn e -> closeConnection (); raise e
  | Nothing -> raise (Util.Fatal "Filesystem watcher connection closed")

let badResponse cmd args expected =
  closeConnection ();
  if cmd = "ERROR" then
    raise (Util.Fatal ("Filesystem watcher error: " ^ (unquote args) ^ "\n\
                        The watcher can be disabled by setting preference \
                        'watch' to false"))
  else
    raise
      (Util.Fatal
         (Format.sprintf
            "Unexpected response '%s %s' from the filesystem watcher \
             (expected %s)" cmd args expected))

let readAck () =
  let (cmd, args) = split_on_space (readLine ()) in
  if cmd <> "OK" then badResponse cmd args "OK"

let readVersion () =
  let (cmd, args) = split_on_space (readLine ()) in
  if cmd <> "VERSION" then badResponse cmd args "VERSION"

let exchangeVersions () =
  let res = startProcess () in
  if res then begin
    emitCmd "VERSION 1\n";
    debug (fun () -> Util.msg "debugging enabled\n"; emitCmd "DEBUG\n");
    readVersion ()
  end;
  res

(****)

type archiveHash = string

let scanning = ref false
let start_path = ref ""

let relpath path =
  let s2 = Path.toString path in
  let l1 = String.length !start_path in
  let l2 = String.length s2 in
  if l1 = 0 then begin
    s2
  end else if l1 = l2 then begin
    assert (s2 = !start_path);
    ""
  end else begin
    assert
      ((l2 >= l1 + 1) && String.sub s2 0 l1 = !start_path && s2.[l1] = '/');
    String.sub s2 (l1 + 1) (l2 - l1 - 1)
  end

let startScanning hash fspath path =
  if connected () then begin
    emitCmd "START %s %s %s\n"
      (quote hash)
      (quote (Fspath.toString fspath)) (quote (Path.toString path));
    readAck ();
    scanning := true;
    start_path := Path.toString path
  end

let scanDirectory path =
  if !scanning then begin
    emitCmd "DIR %s\n" (quote (relpath path));
    readAck ()
  end

let followLink path =
  if !scanning then begin
    emitCmd "LINK %s\n" (quote (relpath path));
    readAck ()
  end

let stopScanning () =
  if !scanning then begin
    scanning := false;
    emitCmd "DONE\n"
  end

let start hash =
  if not (Prefs.read useWatcher) then
    false
  else if not (connected ()) then
    exchangeVersions ()
  else begin
    emitCmd "RESET %s\n" (quote hash);
    true
  end

let running _ = connected ()

let wait hash =
  let c = currentConnection () in
  let (res, u) = Lwt.wait () in
  Mutex.lock c.mu;
  c.change_waiters <- u :: c.change_waiters;
  Mutex.unlock c.mu;
  emitCmd "WAIT %s\n" (quote hash);
  res

(****)

let rec parseChanges l =
  let (cmd, args) = split_on_space (readLine ()) in
  match cmd with
    "CHANGES" ->
      parseChanges l
  | "RECURSIVE" ->
      parseChanges (Path.fromString (unquote args) :: l)
  | "DONE" ->
      List.rev l
  | other ->
      badResponse other args "RECURSIVE or DONE"

let getChanges hash =
  if connected () then begin
    emitCmd "CHANGES %s\n" (quote hash);
    parseChanges []
  end else
    raise (Util.Fatal "No file monitoring helper program found")
