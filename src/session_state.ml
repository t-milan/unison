(* A subsystem's default state belongs to the current domain. Context
   temporarily installs a retained session's state for synchronous work. *)
module type S = sig
  type t
  val create : unit -> t
  val current : unit -> t
  val with_state : t -> (unit -> 'a) -> 'a
  val reset : t -> unit
end

module Make (State : sig
  type t
  val create : unit -> t
  val reset : t -> unit
end) : S with type t = State.t = struct
  include State
  let key = Domain.DLS.new_key create
  let current () = Domain.DLS.get key
  let with_state state f =
    let previous = current () in
    Domain.DLS.set key state;
    Fun.protect ~finally:(fun () -> Domain.DLS.set key previous) f
end
