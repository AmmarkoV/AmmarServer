/-! Model of the chunked body scanner and decoder (chunked_transfer.c, `WalkChunkedBody`). -/
namespace AmmarServer.Chunked

abbrev Bytes := List UInt8
def CR : UInt8 := 13
def LF : UInt8 := 10

inductive Result where
  | incomplete | complete (body : Bytes) | bad | tooBig
  deriving Repr, DecidableEq

/-- What reading one piece of framing gives: it needs more bytes, is malformed, or leaves the rest. -/
inductive Step (α : Type) where
  | more | bad | ok (a : α) (rest : Bytes)

def hexValue (c : UInt8) : Option Nat :=
  let n := c.toNat
  if 48 ≤ n ∧ n ≤ 57 then some (n - 48)
  else if 97 ≤ n ∧ n ≤ 102 then some (n - 87)
  else if 65 ≤ n ∧ n ≤ 70 then some (n - 55)
  else none

def sizeLimit : Nat := (2^64 - 1 - 15) / 16

/-- The digits of a chunk size: the value, how many there were, and the rest. `none` = it would overflow. -/
def digits : Bytes → Nat → Nat → Option (Nat × Nat × Bytes)
  | [], size, n => some (size, n, [])
  | c :: rest, size, n =>
    match hexValue c with
    | none => some (size, n, c :: rest)
    | some v => if size > sizeLimit then none else digits rest (size * 16 + v) (n + 1)

/-- A line break: CR LF, or a bare LF. -/
def lineBreak : Bytes → Step Unit
  | [] => .more
  | c :: rest =>
    if c = LF then .ok () rest
    else if c = CR then
      match rest with
      | [] => .more
      | d :: rest => if d = LF then .ok () rest else .bad
    else .bad

def skipToBreak : Bytes → Bytes
  | [] => []
  | c :: rest => if c = CR ∨ c = LF then c :: rest else skipToBreak rest

def mayFollowSize (c : UInt8) : Bool := c = 59 ∨ c = 32 ∨ c = 9 ∨ c = CR ∨ c = LF

def sizeLine (s : Bytes) : Step Nat :=
  match digits s 0 0 with
  | none => .bad
  | some (_, 0, []) => .more
  | some (_, 0, _ :: _) => .bad
  | some (_, _ + 1, []) => .more
  | some (size, _ + 1, c :: rest) =>
    if mayFollowSize c then
      match lineBreak (skipToBreak (c :: rest)) with
      | .more => .more
      | .bad => .bad
      | .ok _ rest => .ok size rest
    else .bad

/-- Trailer lines up to and including the blank one. `fuel` bounds the recursion, the length is always enough. -/
def trailers : Nat → Bytes → Step Unit
  | 0, _ => .more
  | fuel + 1, s =>
    let atBreak := skipToBreak s
    match lineBreak atBreak with
    | .more => .more
    | .bad => .bad
    | .ok _ rest => if atBreak.length = s.length then .ok () rest else trailers fuel rest

def walk : Nat → Bytes → Nat → Bytes → Result
  | 0, _, _, _ => .incomplete
  | fuel + 1, s, limit, decoded =>
    match sizeLine s with
    | .more => .incomplete
    | .bad => .bad
    | .ok size rest =>
      if decoded.length + size > limit then .tooBig
      else if size = 0 then
        match trailers (rest.length + 1) rest with
        | .more => .incomplete
        | .bad => .bad
        | .ok _ _ => .complete decoded
      else if rest.length < size then .incomplete
      else match lineBreak (rest.drop size) with
        | .more => .incomplete
        | .bad => .bad
        | .ok _ rest' => walk fuel rest' limit (decoded ++ rest.take size)

def decode (s : Bytes) (limit : Nat) : Result := walk (s.length + 1) s limit []

/-! ### The decoded body never exceeds the limit -/

theorem walk_within_limit (fuel : Nat) (s : Bytes) (limit : Nat) (acc body : Bytes)
    (h : walk fuel s limit acc = .complete body) : body.length ≤ limit := by
  induction fuel generalizing s acc with
  | zero => simp [walk] at h
  | succ fuel ih =>
    simp only [walk] at h
    split at h <;> try contradiction
    split at h <;> try contradiction
    split at h
    · split at h <;> try contradiction
      cases h; omega
    · split at h <;> try contradiction
      split at h <;> try contradiction
      exact ih _ _ h

theorem decode_within_limit (s : Bytes) (limit : Nat) (body : Bytes)
    (h : decode s limit = .complete body) : body.length ≤ limit := walk_within_limit _ _ _ _ _ h

/-! ### Decoding what a client encodes gives back exactly the body, whatever follows it on the connection -/

/-- One chunk as sent: a size line, the data, CR LF. The size may be written any way `sizeLine` reads as its length. -/
structure Chunk where
  sizeText : Bytes
  data : Bytes
  nonempty : data ≠ []
  reads : ∀ rest, sizeLine (sizeText ++ rest) = .ok data.length rest

def encode : List Chunk → Bytes
  | [] => [48, CR, LF, CR, LF]
  | c :: cs => c.sizeText ++ (c.data ++ (CR :: LF :: encode cs))

def content (cs : List Chunk) : Bytes := (cs.map (·.data)).flatten

theorem last_chunk (rest : Bytes) : sizeLine (48 :: CR :: LF :: rest) = .ok 0 rest := by
  simp [sizeLine, digits, hexValue, sizeLimit, mayFollowSize, skipToBreak, lineBreak, CR, LF]

theorem walk_encode (cs : List Chunk) (rest : Bytes) (limit : Nat) (acc : Bytes) (fuel : Nat)
    (hf : cs.length < fuel) (hl : (acc ++ content cs).length ≤ limit) :
    walk fuel (encode cs ++ rest) limit acc = .complete (acc ++ content cs) := by
  induction cs generalizing acc fuel with
  | nil =>
    obtain ⟨fuel, rfl⟩ : ∃ k, fuel = k + 1 := ⟨fuel - 1, by simp at hf; omega⟩
    simp only [content, List.map_nil, List.flatten_nil, List.append_nil] at hl ⊢
    simp only [encode, List.cons_append, List.nil_append, walk, last_chunk]
    have : ¬ (acc.length + 0 > limit) := by omega
    rw [ite_eq_right this]
    simp [trailers, skipToBreak, lineBreak, CR, LF]
  | cons c cs ih =>
    obtain ⟨fuel, rfl⟩ : ∃ k, fuel = k + 1 := ⟨fuel - 1, by simp at hf; omega⟩
    have hc : content (c :: cs) = c.data ++ content cs := by simp [content]
    rw [hc] at hl ⊢
    have hpos : c.data.length ≠ 0 := by simpa using c.nonempty
    simp only [encode, List.append_assoc, walk, c.reads]
    have h1 : ¬ (acc.length + c.data.length > limit) := by simp at hl; omega
    have h2 : ¬ ((c.data ++ (CR :: LF :: encode cs ++ rest)).length < c.data.length) := by simp
    simp only [h1, ite_false, hpos, h2, List.drop_left, List.take_left]
    have hb : lineBreak (CR :: LF :: encode cs ++ rest) = .ok () (encode cs ++ rest) := by
      simp [lineBreak, CR, LF]
    rw [hb]
    have := ih (acc ++ c.data) fuel (by simp at hf; omega) (by simpa using hl)
    simpa using this

theorem encode_length (cs : List Chunk) : cs.length < (encode cs).length := by
  induction cs with
  | nil => simp [encode]
  | cons c cs ih => simp [encode]; omega

theorem decode_encode (cs : List Chunk) (rest : Bytes) (limit : Nat) (hl : (content cs).length ≤ limit) :
    decode (encode cs ++ rest) limit = .complete (content cs) := by
  have := walk_encode cs rest limit [] ((encode cs ++ rest).length + 1)
    (by have := encode_length cs; simp; omega) (by simpa using hl)
  simpa [decode] using this

/-! ### Bytes that arrive later never change an answer that was already given -/

theorem digits_append (s t : Bytes) (size n : Nat) :
    (digits s size n = none → digits (s ++ t) size n = none) ∧
    (∀ v k c r, digits s size n = some (v, k, c :: r) → digits (s ++ t) size n = some (v, k, c :: r ++ t)) := by
  induction s generalizing size n with
  | nil => simp [digits]
  | cons c s ih =>
    simp only [List.cons_append, digits]
    split
    · constructor
      · simp
      · intro v k d r h; simp at h ⊢; obtain ⟨rfl, rfl, rfl, rfl⟩ := h; simp
    · split
      · simp
      · exact ih _ _

theorem lineBreak_append (s t : Bytes) :
    (lineBreak s = .bad → lineBreak (s ++ t) = .bad) ∧
    (∀ r, lineBreak s = .ok () r → lineBreak (s ++ t) = .ok () (r ++ t)) := by
  match s with
  | [] => simp [lineBreak]
  | [c] => simp only [lineBreak, List.cons_append, List.nil_append]; split <;> (try split) <;> simp_all
  | c :: d :: r => simp only [lineBreak, List.cons_append]; split <;> (try split) <;> (try split) <;> simp_all

theorem skipToBreak_append (s t : Bytes) (h : skipToBreak s ≠ []) :
    skipToBreak (s ++ t) = skipToBreak s ++ t := by
  induction s with
  | nil => simp [skipToBreak] at h
  | cons c s ih =>
    simp only [List.cons_append, skipToBreak] at h ⊢
    split
    · simp
    · rename_i hc; simp only [hc, ite_false] at h; exact ih h

theorem break_append (s t : Bytes) :
    (lineBreak (skipToBreak s) = .bad → lineBreak (skipToBreak (s ++ t)) = .bad) ∧
    (∀ r, lineBreak (skipToBreak s) = .ok () r → lineBreak (skipToBreak (s ++ t)) = .ok () (r ++ t)) := by
  by_cases h : skipToBreak s = []
  · simp [h, lineBreak]
  · rw [skipToBreak_append s t h]; exact lineBreak_append _ t

theorem sizeLine_append (s t : Bytes) :
    (sizeLine s = .bad → sizeLine (s ++ t) = .bad) ∧
    (∀ v r, sizeLine s = .ok v r → sizeLine (s ++ t) = .ok v (r ++ t)) := by
  have hd := digits_append s t 0 0
  rcases h : digits s 0 0 with _ | ⟨v, k, r⟩
  · simp [sizeLine, h, hd.1 h]
  · cases r with
    | nil => cases k <;> simp [sizeLine, h]
    | cons c r =>
      have h' := hd.2 v k c r h
      cases k with
      | zero => simp [sizeLine, h, h']
      | succ k =>
        have hb := break_append (c :: r) t
        simp only [sizeLine, h, h', List.cons_append] at hb ⊢
        by_cases hm : mayFollowSize c = true
        · simp only [hm, ite_true]
          rcases hl : lineBreak (skipToBreak (c :: r)) with _ | _ | ⟨⟨⟩, q⟩
          · simp
          · simp [hb.1 hl]
          · simp only [hb.2 q hl]; simp
        · simp [hm]

theorem trailers_append (f f' : Nat) (hf : f ≤ f') (s t : Bytes) :
    (trailers f s = .bad → trailers f' (s ++ t) = .bad) ∧
    (∀ r, trailers f s = .ok () r → trailers f' (s ++ t) = .ok () (r ++ t)) := by
  induction f generalizing f' s with
  | zero => simp [trailers]
  | succ f ih =>
    obtain ⟨f', rfl⟩ : ∃ k, f' = k + 1 := ⟨f' - 1, by omega⟩
    by_cases hs : skipToBreak s = []
    · simp [trailers, hs, lineBreak]
    · have hb := lineBreak_append (skipToBreak s) t
      simp only [trailers, skipToBreak_append s t hs]
      rcases hl : lineBreak (skipToBreak s) with _ | _ | ⟨⟨⟩, q⟩
      · simp
      · simp [hb.1 hl]
      · simp only [hb.2 q hl, List.length_append]
        by_cases he : (skipToBreak s).length = s.length
        · simp [he]
        · have he' : ¬ ((skipToBreak s).length + t.length = s.length + t.length) := by omega
          rw [ite_eq_right he, ite_eq_right he']
          exact ih f' (by omega) q

theorem walk_append (f f' : Nat) (hf : f ≤ f') (s t : Bytes) (limit : Nat) (acc : Bytes)
    (h : walk f s limit acc ≠ .incomplete) : walk f' (s ++ t) limit acc = walk f s limit acc := by
  induction f generalizing f' s acc with
  | zero => simp [walk] at h
  | succ f ih =>
    obtain ⟨f', rfl⟩ : ∃ k, f' = k + 1 := ⟨f' - 1, by omega⟩
    have hz := sizeLine_append s t
    simp only [walk] at h ⊢
    rcases hl : sizeLine s with _ | _ | ⟨size, rest⟩
    · simp [hl] at h
    · simp [hz.1 hl]
    · rw [hl] at h
      rw [hz.2 _ _ hl]
      simp only at h ⊢
      by_cases h1 : acc.length + size > limit
      · simp [h1]
      · rw [ite_eq_right h1] at h
        rw [ite_eq_right h1, ite_eq_right h1]
        by_cases h2 : size = 0
        · rw [ite_eq_left h2] at h
          rw [ite_eq_left h2, ite_eq_left h2]
          have ht := trailers_append (rest.length + 1) ((rest ++ t).length + 1) (by simp) rest t
          rcases hq : trailers (rest.length + 1) rest with _ | _ | ⟨⟨⟩, q⟩
          · simp [hq] at h
          · rw [ht.1 hq]
          · rw [ht.2 q hq]
        · rw [ite_eq_right h2] at h
          rw [ite_eq_right h2, ite_eq_right h2]
          by_cases h3 : rest.length < size
          · simp [h3] at h
          · have h3' : ¬ ((rest ++ t).length < size) := by simp; omega
            rw [ite_eq_right h3] at h
            rw [ite_eq_right h3, ite_eq_right h3']
            have hle : size ≤ rest.length := by omega
            rw [List.drop_append_of_le_length hle, List.take_append_of_le_length hle]
            have hb := lineBreak_append (rest.drop size) t
            rcases hq : lineBreak (rest.drop size) with _ | _ | ⟨⟨⟩, q⟩
            · simp [hq] at h
            · simp [hb.1 hq]
            · rw [hq] at h
              rw [hb.2 q hq]
              exact ih f' (by omega) q _ h

/-- Once the scanner has answered anything but "incomplete", more bytes on the connection do not change it. -/
theorem answer_is_final (s t : Bytes) (limit : Nat) (h : decode s limit ≠ .incomplete) :
    decode (s ++ t) limit = decode s limit := walk_append _ _ (by simp) s t limit [] h

/-- However a valid body is cut into packets, no part of it is refused while it is still arriving. -/
theorem partial_body_not_refused (s t body : Bytes) (limit : Nat)
    (h : decode (s ++ t) limit = .complete body) :
    decode s limit = .incomplete ∨ decode s limit = .complete body := by
  by_cases hi : decode s limit = .incomplete
  · exact .inl hi
  · exact .inr (by rw [← answer_is_final s t limit hi, h])

end AmmarServer.Chunked
