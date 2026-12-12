(* Unison file synchronizer: src/context.mli *)
(* Domain-local session state for sequentially retained comparisons.
   Concurrent Lwt jobs on one domain share the installed context. *)

type t = {
  config   : Prefs.Config.t;
  progress : Uutil.State.t;
  messages : Trace.State.t;
  warnings : Util.Warnings.t;
  uids     : Props.UidCache.t;
  gids     : Props.GidCache.t;
  features : Features.State.t;
  xattrs   : Propsdata.Xattr.State.t;
  acls     : Propsdata.ACL.State.t;
  temp     : Os.Temp.t;
  links    : Fileinfo.Links.t;
  globals  : Globals.State.t;
  update   : Update.State.t;
  xferhint : Xferhint.State.t;
  fpcache  : Fpcache.State.t;
  remote   : Remote.State.t;
  abort    : Abort.State.t;
  recon    : Recon.State.t;
  moves    : Moves.State.t;
  copy     : Copy.State.t;
}

(** Create a fresh session context with default
    preferences (or the provided [config]) and empty runtime caches. *)
val create : ?config:Prefs.Config.t -> unit -> t

(** Snapshot the currently active context for this OCaml Domain. *)
val current : unit -> t

(** Execute [f ()] with [ctx] installed as the active session context on
    the current OCaml Domain, restoring the previous context on exit or
    exception. *)
val with_context : t -> (unit -> 'a) -> 'a

(** Reset all runtime caches, locks, and preferences in [ctx]. *)
val reset : t -> unit

(** Wire server-side per-connection context isolation into [Remote].
    Idempotent; called once during startup in [Main]. *)
val init : unit -> unit
