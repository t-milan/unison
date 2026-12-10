(* Unison file synchronizer: src/context.ml *)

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

let create ?config () =
  let config =
    match config with
    | Some c -> c
    | None -> Prefs.Config.create ()
  in
  {
    config;
    globals = Globals.State.create ();
    update = Update.State.create ();
    xferhint = Xferhint.State.create ();
    fpcache = Fpcache.State.create ();
    remote = Remote.State.create ();
    abort = Abort.State.create ();
    recon = Recon.State.create ();
    moves = Moves.State.create ();
    copy = Copy.State.create ();
  }

let current () = {
  config = Prefs.Config.current ();
  globals = Globals.State.current ();
  update = Update.State.current ();
  xferhint = Xferhint.State.current ();
  fpcache = Fpcache.State.current ();
  remote = Remote.State.current ();
  abort = Abort.State.current ();
  recon = Recon.State.current ();
  moves = Moves.State.current ();
  copy = Copy.State.current ();
}

let with_context ctx f =
  Prefs.Config.with_config ctx.config (fun () ->
  Globals.State.with_state ctx.globals (fun () ->
  Update.State.with_state ctx.update (fun () ->
  Xferhint.State.with_state ctx.xferhint (fun () ->
  Fpcache.State.with_state ctx.fpcache (fun () ->
  Remote.State.with_state ctx.remote (fun () ->
  Abort.State.with_state ctx.abort (fun () ->
  Recon.State.with_state ctx.recon (fun () ->
  Moves.State.with_state ctx.moves (fun () ->
  Copy.State.with_state ctx.copy f)))))))))

let reset ctx =
  Update.State.reset ctx.update;
  Xferhint.State.reset ctx.xferhint;
  Fpcache.State.reset ctx.fpcache;
  Remote.State.reset ctx.remote;
  Globals.State.reset ctx.globals;
  Abort.State.reset ctx.abort;
  Recon.State.reset ctx.recon;
  Moves.State.reset ctx.moves;
  Copy.State.reset ctx.copy;
  Prefs.Config.reset ctx.config

let init_done = ref false

let init () =
  if not !init_done then begin
    init_done := true;
    Remote.set_server_session_wrapper (fun f ->
      let ctx = create () in
      Fun.protect
        ~finally:(fun () -> reset ctx)
        (fun () -> with_context ctx f))
  end
