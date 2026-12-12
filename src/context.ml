(* Unison file synchronizer: src/context.ml *)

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

let create ?config () =
  let config =
    match config with
    | Some c -> c
    | None -> Prefs.Config.create ()
  in
  {
    config;
    progress = Uutil.State.create ();
    messages = Trace.State.create ();
    warnings = Util.Warnings.create ();
    uids = Props.UidCache.create ();
    gids = Props.GidCache.create ();
    features = Features.State.create ();
    xattrs = Propsdata.Xattr.State.create ();
    acls = Propsdata.ACL.State.create ();
    temp = Os.Temp.create ();
    links = Fileinfo.Links.create ();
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
  progress = Uutil.State.current ();
  messages = Trace.State.current ();
  warnings = Util.Warnings.current ();
  uids = Props.UidCache.current ();
  gids = Props.GidCache.current ();
  features = Features.State.current ();
  xattrs = Propsdata.Xattr.State.current ();
  acls = Propsdata.ACL.State.current ();
  temp = Os.Temp.current ();
  links = Fileinfo.Links.current ();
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
  let ( let* ) scope body = scope body in
  let* () = Prefs.Config.with_config ctx.config in
  let* () = Uutil.State.with_state ctx.progress in
  let* () = Trace.State.with_state ctx.messages in
  let* () = Util.Warnings.with_state ctx.warnings in
  let* () = Props.UidCache.with_state ctx.uids in
  let* () = Props.GidCache.with_state ctx.gids in
  let* () = Features.State.with_state ctx.features in
  let* () = Propsdata.Xattr.State.with_state ctx.xattrs in
  let* () = Propsdata.ACL.State.with_state ctx.acls in
  let* () = Os.Temp.with_state ctx.temp in
  let* () = Fileinfo.Links.with_state ctx.links in
  let* () = Globals.State.with_state ctx.globals in
  let* () = Update.State.with_state ctx.update in
  let* () = Xferhint.State.with_state ctx.xferhint in
  let* () = Fpcache.State.with_state ctx.fpcache in
  let* () = Remote.State.with_state ctx.remote in
  let* () = Abort.State.with_state ctx.abort in
  let* () = Recon.State.with_state ctx.recon in
  let* () = Moves.State.with_state ctx.moves in
  Copy.State.with_state ctx.copy f

let reset ctx =
  Uutil.State.reset ctx.progress;
  Trace.State.reset ctx.messages;
  Util.Warnings.reset ctx.warnings;
  Props.UidCache.reset ctx.uids;
  Props.GidCache.reset ctx.gids;
  Features.State.reset ctx.features;
  Propsdata.Xattr.State.reset ctx.xattrs;
  Propsdata.ACL.State.reset ctx.acls;
  Os.Temp.reset ctx.temp;
  Fileinfo.Links.reset ctx.links;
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
