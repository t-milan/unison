(* Unison file synchronizer: src/context.mli *)
(* Explicit per-session execution context encapsulating all mutable engine
   state (preferences, roots, archive caches, locks, transfer hints,
   fingerprint cache, RPC connections, abort flags, reconciliation & copy
   state). Backed by OCaml 5 Domain-Local Storage (Domain.DLS) for zero-
   contention multicore isolation. *)

type t = {
  config   : Prefs.Config.t;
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

(** Create a fresh, completely isolated session context with default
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
