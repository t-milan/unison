(* Interleave two local traversals at actual cache misses. Each traversal
   has one outstanding request here. SSD read-ahead keeps its own window. *)
let independent a b =
  match a, b with
  | Some x, Some y -> x >= 0 && y >= 0 && x <> y
  | _ -> false

type request = {
  read : (unit -> unit) -> string;
  progress : unit -> unit;
}
type _ Effect.t += Read : request -> string Effect.t
let enabled = Domain.DLS.new_key (fun () -> false)

let read ~progress f =
  if Domain.DLS.get enabled then Effect.perform (Read {read = f; progress})
  else f progress

exception Stopped

let run ~scope scan left right =
  let open Effect.Deep in
  if Domain.DLS.get enabled then invalid_arg "nested paired comparison";
  let stop = Atomic.make false in
  let lock = Mutex.create () in
  let incoming = Condition.create () and ready = Condition.create () in
  let tasks = Queue.create () and replies = Queue.create () in
  let push q cond f =
    Mutex.protect lock (fun () -> Queue.add f q; Condition.signal cond)
  in
  let take q cond =
    Mutex.protect lock (fun () ->
        while Queue.is_empty q && not (Atomic.get stop) do
          Condition.wait cond lock
        done;
        if Atomic.get stop then None else Queue.take_opt q)
  in
  let rec worker () =
    match take tasks incoming with
    | None -> ()
    | Some task -> task (); worker ()
  in
  let workers = ref [] in
  let submit request status resume =
    if !workers = [] then
      for _ = 1 to 2 do workers := Domain.spawn worker :: !workers done;
    push tasks incoming (fun () ->
        let last = ref 0. in
        let reporting = Atomic.make false in
        let checkpoint () =
          if Atomic.get stop then raise Stopped;
          let now = Unix.gettimeofday () in
          (* The other traversal might be blocked in a filesystem call.
             Keep at most one pending progress event per active read. *)
          if (now -. !last >= 0.05 || now < !last) &&
             Atomic.compare_and_set reporting false true then begin
            last := now;
            push replies ready (fun () -> Atomic.set reporting false; status ())
          end
        in
        let result = try Ok (request.read checkpoint) with exn -> Error exn in
        push replies ready (fun () -> resume result))
  in
  let traversal root =
    let install = scope root in
    let result = ref None and cancel = ref None in
    let start () =
      install (fun () ->
        match_with scan root {
          retc = (fun v -> result := Some v);
          exnc = raise;
          effc = (fun (type a) (op : a Effect.t) ->
            match op with
            | Read request ->
                Some (fun (k : (a, unit) continuation) ->
                    cancel := Some (fun () -> install (fun () -> discontinue k Stopped));
                    submit request (fun () -> install request.progress)
                      (fun outcome ->
                        cancel := None;
                        install (fun () ->
                          match outcome with
                          | Ok digest -> continue k digest
                          | Error e -> discontinue k e)))
            | _ -> None)
        })
    in
    let unwind () =
      (* Run suspended Fun.protect finalizers, including Fpcache.finish.
         Preserve the original failure if peer cleanup also fails. *)
      Option.iter (fun f -> try f () with _ -> ()) !cancel
    in
    start, result, unwind
  in
  let start_a, a, unwind_a = traversal left in
  let start_b, b, unwind_b = traversal right in
  let rec pump () =
    match !a, !b with
    | Some x, Some y -> x, y
    | _ -> Option.get (take replies ready) (); pump ()
  in
  Fun.protect ~finally:(fun () ->
      Domain.DLS.set enabled false;
      Mutex.protect lock (fun () ->
          Atomic.set stop true;
          Condition.broadcast incoming);
      List.iter Domain.join !workers;
      unwind_a ();
      unwind_b ())
    (fun () ->
       Domain.DLS.set enabled true;
       start_a ();
       start_b ();
       pump ())
