(* A label selects a drive only when installing local Windows roots. Keep
   the resulting letter fixed for the lifetime of the reviewed comparison. *)
type t = { label : string; letter : char; serial : int32 }

let drives () =
  Util.convertUnixErrorsToFatal "reading Windows drive labels" System.windows_drive_labels

let find drives label =
  let key = Unicode.normalize label in
  match List.filter (fun (_, name, _) -> Unicode.normalize name = key) drives with
  | [letter, _, serial] -> { label; letter; serial }
  | [] ->
      raise (Util.Fatal (Printf.sprintf
        "No mounted local drive has the label [%s]. Connect the drive or check its name, then compare again."
        label))
  | matches ->
      let letters = List.map (fun (c, _, _) -> Printf.sprintf "%c:" c) matches in
      raise (Util.Fatal (Printf.sprintf
        "More than one drive has the label [%s] (%s). Use a unique label or specify a drive letter."
        label (String.concat ", " letters)))

(* Accept both [Storage]:\folder and [Storage]\:\folder. Only the colon
   marks this syntax, so an ordinary relative path like [data]\file works. *)
let resolve drives path =
  if not (String.starts_with ~prefix:"[" path) then None else
  match String.index_opt path ':' with
  | Some i when i >= 2 && (path.[i-1] = ']' ||
                           (i >= 3 && path.[i-2] = ']' && path.[i-1] = '\\')) ->
      let stop = if path.[i-1] = ']' then i-1 else i-2 in
      let label = String.sub path 1 (stop-1) in
      if String.trim label = "" || String.contains label '\\' || String.contains label '/'
         || i+1 = String.length path || (path.[i+1] <> '\\' && path.[i+1] <> '/')
      then raise (Util.Fatal "Use a nonempty drive label and an absolute folder path, such as [Storage]:\\test.");
      let drive = find (Lazy.force drives) label in
      Some (drive, String.make 1 drive.letter ^ String.sub path i (String.length path - i))
  | _ -> None

let archive_path drive canonical =
  if not (String.starts_with ~prefix:(Printf.sprintf "%c:/" drive.letter) canonical) then
    raise (Util.Fatal (Printf.sprintf "The folder %s is outside drive [%s]." canonical drive.label));
  Printf.sprintf "[%s]%s" (Unicode.normalize drive.label)
    (String.sub canonical 1 (String.length canonical - 1))

let check drives drive =
  if find drives drive.label <> drive then
    raise (Util.Fatal (Printf.sprintf
      "Drive [%s] changed since the folders were opened. Reconnect the original drive and compare again."
      drive.label))
