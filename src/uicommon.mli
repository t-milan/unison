(* Unison file synchronizer: src/uicommon.mli *)
(* Copyright 1999-2020, Benjamin C. Pierce (see COPYING for details) *)

(* Kinds of UI *)
type interface =
   Text
 | Graphic
 | Ipc

val minterface : interface Umarshal.t

(* The interface of a concrete UI implementation *)
module type UI =
sig
  val start : interface -> unit
  val defaultUi : interface
end

(* User preference: when true, ask fewer questions *)
val auto : bool Prefs.t

(* User preference: How tall to make the main window in the GTK ui *)
val mainWindowHeight : int Prefs.t

(* User preference: Expert mode *)
val expert : bool Prefs.t

(* User preference: Whether to display 'contacting server' message *)
val contactquietly : bool Prefs.t

(* User preference: The 'contacting server' message itself *)
val contactingServerMsg : unit -> string

(* User preference: Descriptive label for this profile *)
val profileLabel : string Prefs.t

(* User preference: Synchronize repeatedly *)
val repeat : [ `NoRepeat | `Interval of int | `Watch
  | `WatchAndInterval of int | `Invalid of string * exn ] Prefs.t

(* User preference: Try failing paths N times *)
val retry : int Prefs.t

(* User preference: confirmation before committing merge results *)
val confirmmerge : bool Prefs.t

val runTestsPrefName : string

val runtests : bool Prefs.t

val testServer : bool Prefs.t

(* Format the information about current contents of a path in one replica (the second argument
   is used as a separator) *)
val details2string : Common.reconItem -> string -> string

(* Format a path, eliding initial components that are the same as the
   previous path *)
val displayPath : Path.t -> Path.t -> string

(* Format the names of the roots for display at the head of the
   corresponding columns in the UI *)
val roots2string : unit -> string
val roots2niceStrings : int -> Common.root * Common.root -> string * string

(* Format a reconItem (and its status string) for display, eliding
   initial components that are the same as the previous path *)
val reconItem2string : Path.t -> Common.reconItem -> string -> string

type action = AError | ASkip of bool | ALtoR of bool | ARtoL of bool | AMerge

(* Same as previous function, but returns a tuple of strings *)
val reconItem2stringList :
  Path.t -> Common.reconItem -> string * action * string * string

(* Format an exception for display *)
val exn2string : exn -> string

(* Calculate and display differences for a file *)
val showDiffs :
     Common.reconItem           (* what path *)
  -> (string->string->unit)     (* how to display the (title and) result *)
  -> (string->unit)             (* how to display errors *)
  -> Uutil.File.t               (* id for transfer progress reports *)
  -> unit

val dangerousPathMsg : Path.t list -> string

(* Utilities for adding ignore patterns *)
val ignorePath : Path.t -> string
val ignoreName : Path.t -> string
val ignoreExt  : Path.t -> string
val addIgnorePattern : string -> unit

val usageMsg : string

val shortUsageMsg : string

val uiInitClRootsAndProfile :
    ?prepDebug:(unit -> unit) ->
    unit ->
    (string option, string) result

val initPrefs :
  profileName:string ->
  promptForRoots:(unit -> (string * string) option) ->
  ?prepDebug:(unit -> unit) ->
  unit ->
  unit

val clearClRoots : unit -> unit

(* Make sure remote connections (if any) corresponding to active roots
   are established and (re-)establish them if necessary.
   [initPrefs] must be called before [connectRoots]. *)
val connectRoots :
  ?termInteract:(string -> Terminal.termInteract) ->
  displayWaitMessage:(unit -> unit) ->
  unit ->
  unit

val validateAndFixupPrefs : unit -> unit Lwt.t

(* Exit codes *)
val perfectExit: int   (* when everything's okay *)
val skippyExit: int    (* when some items were skipped, but no failure occurred *)
val failedExit: int    (* when there's some non-fatal failure *)
val fatalExit: int     (* when fatal failure occurred *)
val exitCode: bool * bool -> int
(* (anySkipped?, anyFailure?) -> exit code *)

(* Initialization *)
val testFunction : (unit->unit) ref

(* Profile scanning and selection *)
type profileInfo = {roots:string list; label:string option; key:string option}

val profileKeymap : (string * profileInfo) option array

val profilesAndRoots : (string * profileInfo) list ref

val scanProfiles : unit -> unit

(* Update propagation *)
val transportStart : unit -> unit
val transportFinish : unit -> unit

val transportItems : 'a array -> ('a -> bool) -> (int -> 'a -> unit Lwt.t) -> unit

(* Statistics of update propagation *)
module Stats : sig
  type t
  val init :
       Uutil.Filesize.t (* Total size to complete 100% *)
    -> t
  val update :
       t
    -> float            (* Current absolute time *)
    -> Uutil.Filesize.t (* Current completed size (not delta) *)
    -> unit
  val curRate : t -> float (* Current progress rate, very volatile *)
  val avgRate1 : t -> float (* Moving average of the rate above, more stable *)
  val avgRate2 : t -> float (* Double moving average, very stable *)
  val eta : t -> ?rate:float -> string -> string (* Defaults to rate2 *)
end

(* Unified sync-session controller shared by CLI (uitext) and IPC (uiipc) *)
module Session : sig
  type direction_change =
    | DirLeftToRight
    | DirRightToLeft
    | DirMerge
    | DirSkip
    | DirRevert
    | DirNewer
    | DirOlder
    | DirChanged
    | DirInvert

  type item_summary = {
    updates_to_do : int;
    skipped : int;
    bytes_to_root1 : Uutil.Filesize.t;
    bytes_to_root2 : Uutil.Filesize.t;
    total_bytes : Uutil.Filesize.t;
  }

  type scan_result = {
    items : Common.reconItem list;
    any_equal_updates : bool;
    dangerous_paths : Path.t list;
    found_archives : bool;
  }

  type progress_event = {
    index : int;
    path : Path.t;
    item_bytes_transferred : Uutil.Filesize.t;
    item_bytes_total : Uutil.Filesize.t;
    total_items_transferred : int;
    total_items_to_transfer : int;
    total_bytes_transferred : Uutil.Filesize.t;
    total_bytes_to_transfer : Uutil.Filesize.t;
    percent : float;
    rate_bytes_per_sec : float;
    eta : string;
    entry_path : string; (* May be inside the directory at [path] *)
    entries_done : int;  (* Files, links and directories, unlike items *)
    entries_total : int;
  }

  type item_outcome =
    | ItemSucceeded of { index : int; path : Path.t; partial : bool }
    | ItemFailed of { index : int; path : Path.t; error : string }

  type propagate_result = {
    transferred : int;
    skipped : int;
    failed_paths : (Path.t * string) list;
    partial_paths : Path.t list;
    not_started : int;
    aborted : bool;
  }

  val summarize : Common.reconItem list -> item_summary

  (* Files, links and directories covered by one action, as in [entries_total] *)
  val entry_count : Common.reconItem -> int
  val apply_direction : direction_change -> Common.reconItem -> bool

  val with_archive_locks : (unit -> 'a) -> 'a
  val unlock_archives : unit -> unit

  val open_profile :
    ?displayWaitMessage:(unit -> unit) ->
    string ->
    unit

  val open_roots :
    ?displayWaitMessage:(unit -> unit) ->
    ?prefs:string list ->
    string ->
    string ->
    unit

  val close_session : unit -> unit

  val scan :
    ?wantWatcher:bool ->
    ?pathsOpt:(Path.t list * Path.t list) option ->
    ?on_status:(string -> unit) ->
    ?on_phase:([ `Loading | `Scanning of Fspath.t | `Reconciling | `Saving ] -> unit) ->
    displayWaitMessage:(unit -> unit) ->
    unit ->
    scan_result

  val propagate :
    ?on_progress:(progress_event -> unit) ->
    ?on_item_done:(item_outcome -> unit) ->
    ?verify_merge:(string -> string -> bool) ->
    ?wrap_transport:((unit -> unit) -> unit) ->
    ?abort_requested:(unit -> bool) ->
    ?poll_abort:(unit -> unit) ->
    ?commit_archive:bool ->
    Common.reconItem list ->
    propagate_result
end
