(* Unison file synchronizer: src/fsmonitor/windows/lwt_win.ml *)

type notify_filter_flag =
    FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME
  | FILE_NOTIFY_CHANGE_ATTRIBUTES | FILE_NOTIFY_CHANGE_SIZE
  | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_LAST_ACCESS
  | FILE_NOTIFY_CHANGE_CREATION | FILE_NOTIFY_CHANGE_SECURITY

type file_action =
    FILE_ACTION_ADDED | FILE_ACTION_REMOVED
  | FILE_ACTION_MODIFIED | FILE_ACTION_RENAMED_OLD_NAME
  | FILE_ACTION_RENAMED_NEW_NAME

type directory_handle = Unix.file_descr

external open_dir : string -> directory_handle = "win_open_directory"
external cancel_dir : directory_handle -> unit = "win_cancel_directory"
external readdirectorychanges_blocking :
  directory_handle -> bool -> notify_filter_flag list ->
  (string * file_action) list = "win_readdirectorychanges_blocking"
external long_name : string -> string = "win_long_path_name"

let open_directory f = open_dir (System_win.extendedPath f)

let close_dir h =
  cancel_dir h;
  Unix.close h

let readdirectorychanges ch recursive flags =
  let (promise, resolver) = Lwt.wait () in
  let result = ref None in
  let notif =
    Lwt_unix.make_notification ~once:true (fun () ->
      match !result with
      | Some (Ok l) -> Lwt.wakeup_later resolver (List.rev l)
      | Some (Error e) -> Lwt.wakeup_later_exn resolver e
      | None -> ())
  in
  ignore
    (Thread.create
       (fun () ->
          let r =
            try Ok (readdirectorychanges_blocking ch recursive flags)
            with e -> Error e
          in
          result := Some r;
          Lwt_unix.send_notification notif)
       ());
  promise

let longpathname root path =
  let epath = System_win.extendedPath (Filename.concat root path)
  and root = System_win.extendedPath (Filename.concat root "") in
  let start = String.length root
  and ln = long_name epath in
  try
    String.sub ln start (String.length ln - start)
  with
  | Invalid_argument _ -> ln
