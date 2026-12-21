(* CPU-only comparison through the engine's public Blake3 API. *)
let mib = 1024 * 1024
let buf = Bytes.init (64 * mib) (fun i -> Char.chr (i mod 251))

let stream block n =
  let h = Blake3.create () in
  let rec loop pos =
    if pos < n then begin
      let len = min block (n - pos) in
      Blake3.update_bytes h buf pos len;
      loop (pos + len)
    end
  in
  loop 0;
  Blake3.finalize h

let sizes = [32; 4096; 65536; mib; 64 * mib]

let check n =
  let digest = Blake3.subbytes buf 0 n in
  List.iter (fun block ->
      if stream block n <> digest then failwith "streaming mismatch") [1009; 65536];
  Printf.printf "%d %s\n" n (Blake3.to_hex digest)

let measure n =
  let hash = if n <= 65536 then Blake3.subbytes buf 0 else stream 65536 in
  let count = min 500_000 (128 * mib / n) in
  ignore (hash n);
  let start = Unix.gettimeofday () in
  for _ = 1 to count do ignore (Sys.opaque_identity (hash n)) done;
  let dt = Unix.gettimeofday () -. start in
  Printf.printf "%d %d %.9f\n%!" n count dt

let () =
  match Sys.argv.(1) with
  | "check" -> List.iter check
      ([0; 1; 63; 64; 65; 1023; 1024; 1025; 4095; 4097; 8191; 8192;
        8193; 65535; 65537; mib + 1; 4 * mib - 1; 4 * mib; 4 * mib + 1] @ sizes)
  | "time" -> List.iter measure sizes
  | _ -> invalid_arg "check or time"
