import AmmarServer.Chunked
import AmmarServer.Containment
import AmmarServer.Decimal
import AmmarServer.HeaderBlock

/-! Reads what the real C functions answered (compare.c) and checks that the models answer the same.
Input: one "= name prefix alphabet length" line per group, then one answer per string, both sides counting through
every string of up to that length in the same order. -/

abbrev Bytes := List UInt8

def hexDigit (c : Char) : Nat := if c.isDigit then c.toNat - 48 else c.toNat - 87

def unhex : List Char → Bytes
  | a :: b :: rest => UInt8.ofNat (hexDigit a * 16 + hexDigit b) :: unhex rest
  | _ => []

def hex (s : Bytes) : String :=
  String.ofList (s.flatMap fun b => [Nat.digitChar (b.toNat / 16), Nat.digitChar (b.toNat % 16)])

def model (name : String) (s : Bytes) : String :=
  let yes (b : Bool) := if b then "1" else "0"
  match name with
  | "chunked" => match AmmarServer.Chunked.decode s 3 with
    | .incomplete => "more" | .bad => "bad" | .tooBig => "big" | .complete body => "ok" ++ hex body
  | "decimal" => match AmmarServer.Decimal.parse s with | none => "no" | some n => toString n
  | "header" => yes (AmmarServer.HeaderBlock.wellFormed s)
  | "within" => yes (AmmarServer.Containment.within [47, 97] s)
  | _ => "unknown function"

/-- All strings of the given length over the alphabet, last byte counting fastest. -/
partial def forEach (alphabet : Bytes) (length : Nat) (s : Bytes) (act : Bytes → IO Unit) : IO Unit := do
  if length = 0 then act s else for c in alphabet do forEach alphabet (length - 1) (s ++ [c]) act

partial def main : IO UInt32 := do
  let input ← IO.getStdin
  let mismatches ← IO.mkRef 0
  let rec groups : IO Unit := do
    let line := (← input.getLine).trimAscii.toString
    match line.splitOn " " with
    | ["=", name, pre, alphabet, length] =>
      let checked ← IO.mkRef 0
      for n in [0 : length.toNat! + 1] do
        forEach (unhex alphabet.toList) n (unhex (pre.toList.drop 1)) fun s => do
          let c := (← input.getLine).trimAscii.toString
          checked.modify (· + 1)
          if c != model name s then
            if (← mismatches.get) < 10 then IO.println s!"  {name} {hex s}: C says {c}, the model says {model name s}"
            mismatches.modify (· + 1)
      IO.println s!"  {name}: {← checked.get} inputs compared"
      groups
    | ["end"] => pure ()
    | _ => mismatches.modify (· + 1); IO.println s!"  unexpected input: {line}"
  groups
  let bad ← mismatches.get
  IO.println (if bad == 0 then "  C and Lean agree" else s!"  {bad} DIFFERENCES")
  return if bad == 0 then 0 else 1
