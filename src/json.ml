(* Unison file synchronizer: src/json.ml *)
(* Minimal, strict, zero-dependency RFC 8259 JSON codec for IPC. *)

type t =
  | Null
  | Bool of bool
  | Int of int64
  | Float of float
  | String of string
  | Array of t list
  | Object of (string * t) list
  | Encoded of string

exception Parse_error of string

let max_depth = 128

(* ---------------- Encoding ---------------- *)

let hex_digit n =
  Char.chr (if n < 10 then Char.code '0' + n else Char.code 'a' + (n - 10))

let write_escaped_string buf s =
  Buffer.add_char buf '"';
  let len = String.length s in
  let rec plain i =
    i = len || (match String.unsafe_get s i with
      | '"' | '\\' | '\000'..'\031' -> false
      | _ -> plain (i + 1)) in
  if plain 0 then Buffer.add_string buf s else
  for i = 0 to len - 1 do
    match s.[i] with
    | '"' -> Buffer.add_string buf "\\\""
    | '\\' -> Buffer.add_string buf "\\\\"
    | '\b' -> Buffer.add_string buf "\\b"
    | '\012' -> Buffer.add_string buf "\\f"
    | '\n' -> Buffer.add_string buf "\\n"
    | '\r' -> Buffer.add_string buf "\\r"
    | '\t' -> Buffer.add_string buf "\\t"
    | c when Char.code c < 0x20 ->
        let code = Char.code c in
        Buffer.add_string buf "\\u00";
        Buffer.add_char buf (hex_digit ((code lsr 4) land 0xf));
        Buffer.add_char buf (hex_digit (code land 0xf))
    | c -> Buffer.add_char buf c
  done;
  Buffer.add_char buf '"'

(* Works on negative numbers so that [min_int] needs no special case. *)
let write_int buf n =
  let rec digits n =
    if n <= -10 then digits (n / 10);
    Buffer.add_char buf (Char.unsafe_chr (48 - n mod 10)) in
  if n < 0 then (Buffer.add_char buf '-'; digits n) else digits (-n)

let rec write_value buf = function
  | Null -> Buffer.add_string buf "null"
  | Bool true -> Buffer.add_string buf "true"
  | Bool false -> Buffer.add_string buf "false"
  | Encoded s -> Buffer.add_string buf s
  | Int n ->
      let i = Int64.to_int n in
      if Int64.equal (Int64.of_int i) n then write_int buf i
      else Buffer.add_string buf (Int64.to_string n)
  | Float f ->
      (* Whole numbers, such as most file times, without slow formatting.
         Negative zero keeps its sign below. *)
      if Float.is_integer f && Float.abs f < 1e15 && f <> 0. then begin
        write_int buf (int_of_float f);
        Buffer.add_string buf ".0"
      end else if Float.is_finite f then begin
        let s = Printf.sprintf "%.17g" f in
        Buffer.add_string buf s;
        if not (String.contains s '.' || String.contains s 'e' || String.contains s 'E')
        then Buffer.add_string buf ".0"
      end else
        Buffer.add_string buf "null"
  | String s -> write_escaped_string buf s
  | Array items ->
      Buffer.add_char buf '[';
      List.iteri
        (fun i v ->
          if i > 0 then Buffer.add_char buf ',';
          write_value buf v)
        items;
      Buffer.add_char buf ']'
  | Object fields ->
      Buffer.add_char buf '{';
      List.iteri
        (fun i (k, v) ->
          if i > 0 then Buffer.add_char buf ',';
          write_escaped_string buf k;
          Buffer.add_char buf ':';
          write_value buf v)
        fields;
      Buffer.add_char buf '}'

let to_string v =
  let buf = Buffer.create 128 in
  write_value buf v;
  Buffer.contents buf

let encoded_array f items =
  let buf = Buffer.create 65536 in
  Buffer.add_char buf '[';
  Array.iteri
    (fun i x ->
      if i > 0 then Buffer.add_char buf ',';
      write_value buf (f i x))
    items;
  Buffer.add_char buf ']';
  Encoded (Buffer.contents buf)

(* ---------------- Decoding ---------------- *)

type parser = {
  src : string;
  len : int;
  mutable pos : int;
}

let fail p msg =
  raise (Parse_error (Printf.sprintf "JSON parse error at offset %d: %s" p.pos msg))

let skip_ws p =
  while
    p.pos < p.len
    &&
    match p.src.[p.pos] with
    | ' ' | '\t' | '\r' | '\n' -> true
    | _ -> false
  do
    p.pos <- p.pos + 1
  done

let peek p =
  if p.pos < p.len then Some p.src.[p.pos] else None

let next_char p =
  if p.pos >= p.len then fail p "unexpected end of input";
  let c = p.src.[p.pos] in
  p.pos <- p.pos + 1;
  c

let expect_literal p lit =
  let n = String.length lit in
  if p.pos + n > p.len || String.sub p.src p.pos n <> lit then
    fail p ("expected '" ^ lit ^ "'");
  p.pos <- p.pos + n

let parse_hex4 p =
  let digit () =
    match next_char p with
    | '0' .. '9' as c -> Char.code c - Char.code '0'
    | 'a' .. 'f' as c -> 10 + Char.code c - Char.code 'a'
    | 'A' .. 'F' as c -> 10 + Char.code c - Char.code 'A'
    | _ -> fail p "invalid hex digit in \\u escape"
  in
  let a = digit () in
  let b = digit () in
  let c = digit () in
  let d = digit () in
  (a lsl 12) lor (b lsl 8) lor (c lsl 4) lor d

let add_utf8_codepoint buf cp =
  if cp <= 0x7F then
    Buffer.add_char buf (Char.chr cp)
  else if cp <= 0x7FF then begin
    Buffer.add_char buf (Char.chr (0xC0 lor (cp lsr 6)));
    Buffer.add_char buf (Char.chr (0x80 lor (cp land 0x3F)))
  end else if cp <= 0xFFFF then begin
    Buffer.add_char buf (Char.chr (0xE0 lor (cp lsr 12)));
    Buffer.add_char buf (Char.chr (0x80 lor ((cp lsr 6) land 0x3F)));
    Buffer.add_char buf (Char.chr (0x80 lor (cp land 0x3F)))
  end else begin
    Buffer.add_char buf (Char.chr (0xF0 lor (cp lsr 18)));
    Buffer.add_char buf (Char.chr (0x80 lor ((cp lsr 12) land 0x3F)));
    Buffer.add_char buf (Char.chr (0x80 lor ((cp lsr 6) land 0x3F)));
    Buffer.add_char buf (Char.chr (0x80 lor (cp land 0x3F)))
  end

let parse_string p =
  if next_char p <> '"' then fail p "expected '\"'";
  let buf = Buffer.create 32 in
  let rec loop () =
    match next_char p with
    | '"' -> Buffer.contents buf
    | '\\' ->
        begin match next_char p with
        | '"' -> Buffer.add_char buf '"'
        | '\\' -> Buffer.add_char buf '\\'
        | '/' -> Buffer.add_char buf '/'
        | 'b' -> Buffer.add_char buf '\b'
        | 'f' -> Buffer.add_char buf '\012'
        | 'n' -> Buffer.add_char buf '\n'
        | 'r' -> Buffer.add_char buf '\r'
        | 't' -> Buffer.add_char buf '\t'
        | 'u' ->
            let u1 = parse_hex4 p in
            if u1 >= 0xD800 && u1 <= 0xDBFF then begin
              if p.pos + 2 > p.len || p.src.[p.pos] <> '\\' || p.src.[p.pos + 1] <> 'u'
              then fail p "unpaired high UTF-16 surrogate";
              p.pos <- p.pos + 2;
              let u2 = parse_hex4 p in
              if u2 < 0xDC00 || u2 > 0xDFFF then
                fail p "invalid low UTF-16 surrogate";
              let cp = 0x10000 + (((u1 - 0xD800) lsl 10) lor (u2 - 0xDC00)) in
              add_utf8_codepoint buf cp
            end else if u1 >= 0xDC00 && u1 <= 0xDFFF then
              fail p "unexpected low UTF-16 surrogate"
            else
              add_utf8_codepoint buf u1
        | _ -> fail p "invalid escape sequence"
        end;
        loop ()
    | c when Char.code c < 0x20 ->
        fail p "unescaped control character in string"
    | c ->
        Buffer.add_char buf c;
        loop ()
  in
  loop ()

let parse_number p =
  let start = p.pos in
  if p.pos < p.len && p.src.[p.pos] = '-' then p.pos <- p.pos + 1;
  if p.pos >= p.len then fail p "invalid number";
  begin match p.src.[p.pos] with
  | '0' -> p.pos <- p.pos + 1
  | '1' .. '9' ->
      p.pos <- p.pos + 1;
      while p.pos < p.len && p.src.[p.pos] >= '0' && p.src.[p.pos] <= '9' do
        p.pos <- p.pos + 1
      done
  | _ -> fail p "invalid number"
  end;
  let is_float = ref false in
  if p.pos < p.len && p.src.[p.pos] = '.' then begin
    is_float := true;
    p.pos <- p.pos + 1;
    if p.pos >= p.len || p.src.[p.pos] < '0' || p.src.[p.pos] > '9' then
      fail p "expected digit after decimal point";
    while p.pos < p.len && p.src.[p.pos] >= '0' && p.src.[p.pos] <= '9' do
      p.pos <- p.pos + 1
    done
  end;
  if p.pos < p.len && (p.src.[p.pos] = 'e' || p.src.[p.pos] = 'E') then begin
    is_float := true;
    p.pos <- p.pos + 1;
    if p.pos < p.len && (p.src.[p.pos] = '+' || p.src.[p.pos] = '-') then
      p.pos <- p.pos + 1;
    if p.pos >= p.len || p.src.[p.pos] < '0' || p.src.[p.pos] > '9' then
      fail p "expected digit in exponent";
    while p.pos < p.len && p.src.[p.pos] >= '0' && p.src.[p.pos] <= '9' do
      p.pos <- p.pos + 1
    done
  end;
  let raw = String.sub p.src start (p.pos - start) in
  if not !is_float then
    match Int64.of_string_opt raw with
    | Some n -> Int n
    | None -> (
        match float_of_string_opt raw with
        | Some f -> Float f
        | None -> fail p "number out of range")
  else
    match float_of_string_opt raw with
    | Some f -> Float f
    | None -> fail p "invalid float"

let rec parse_value depth p =
  if depth > max_depth then fail p "maximum nesting depth exceeded";
  skip_ws p;
  match peek p with
  | None -> fail p "unexpected end of input"
  | Some 'n' -> expect_literal p "null"; Null
  | Some 't' -> expect_literal p "true"; Bool true
  | Some 'f' -> expect_literal p "false"; Bool false
  | Some '"' -> String (parse_string p)
  | Some '[' -> parse_array (depth + 1) p
  | Some '{' -> parse_object (depth + 1) p
  | Some ('-' | '0' .. '9') -> parse_number p
  | Some _ -> fail p "unexpected character"

and parse_array depth p =
  ignore (next_char p);
  skip_ws p;
  if peek p = Some ']' then (ignore (next_char p); Array [])
  else
    let rec loop acc =
      let v = parse_value depth p in
      skip_ws p;
      match next_char p with
      | ']' -> Array (List.rev (v :: acc))
      | ',' -> loop (v :: acc)
      | _ -> fail p "expected ',' or ']' in array"
    in
    loop []

and parse_object depth p =
  ignore (next_char p);
  skip_ws p;
  if peek p = Some '}' then (ignore (next_char p); Object [])
  else
    let rec loop acc =
      skip_ws p;
      let k = parse_string p in
      skip_ws p;
      if next_char p <> ':' then fail p "expected ':' after object key";
      let v = parse_value depth p in
      skip_ws p;
      match next_char p with
      | '}' -> Object (List.rev ((k, v) :: acc))
      | ',' -> loop ((k, v) :: acc)
      | _ -> fail p "expected ',' or '}' in object"
    in
    loop []

let of_string s =
  let p = { src = s; len = String.length s; pos = 0 } in
  let v = parse_value 0 p in
  skip_ws p;
  if p.pos <> p.len then fail p "trailing garbage after JSON value";
  v

(* ---------------- Helpers ---------------- *)

let int n = Int (Int64.of_int n)
let int64 n = Int n
let float f = Float f
let string s = String s
let bool b = Bool b
let opt f = function None -> Null | Some x -> f x

let as_object = function Object l -> Some l | _ -> None
let as_string = function String s -> Some s | _ -> None
let as_int64 = function Int n -> Some n | _ -> None
let as_int = function
  | Int n ->
      if n >= Int64.of_int min_int && n <= Int64.of_int max_int then
        Some (Int64.to_int n)
      else None
  | _ -> None
let as_bool = function Bool b -> Some b | _ -> None
let as_list = function Array l -> Some l | _ -> None

let member key = function
  | Object fields -> List.assoc_opt key fields
  | _ -> None
