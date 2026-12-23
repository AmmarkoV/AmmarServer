/-! Model of `HTTPHeaderBlockIsWellFormed` (generic_header_tools.c), the strict check every request header goes
through before it is used by the worker, the epoll fast path or API mode. -/
namespace AmmarServer.HeaderBlock

abbrev Bytes := List UInt8
def CR : UInt8 := 13
def LF : UInt8 := 10
def COLON : UInt8 := 58
def isBlank (c : UInt8) : Bool := c == 32 || c == 9

/-- The bytes before the first LF and the bytes after it. -/
def cutLine : Bytes → Option (Bytes × Bytes)
  | [] => none
  | c :: rest => if c = LF then some ([], rest) else (cutLine rest).map fun (l, r) => (c :: l, r)

def dropLastCR (l : Bytes) : Bytes := if l.getLast? = some CR then l.dropLast else l

/-- A colon comes before any blank. -/
def colonFirst : Bytes → Bool
  | [] => false
  | c :: rest => c == COLON || (!isBlank c && colonFirst rest)

def fieldOk (l : Bytes) : Bool := l.head? != some COLON && colonFirst l

/-- `first` is true for the request line only. -/
def check : Nat → Bool → Bytes → Bool
  | 0, _, _ => false
  | fuel + 1, first, s =>
    match cutLine s with
    | none => false
    | some (raw, rest) =>
      let l := dropLastCR raw
      if l = [] then !first && rest == []
      else if CR ∈ l then false
      else (first || fieldOk l) && check fuel false rest

def wellFormed (s : Bytes) : Bool := check (s.length + 1) true s

/-! ### What an accepted block looks like -/

/-- CR LF or a bare LF. -/
def IsBreak (b : Bytes) : Prop := b = [CR, LF] ∨ b = [LF]

/-- One line without its line break: not empty, and no CR or LF anywhere in it. -/
def IsLine (l : Bytes) : Prop := l ≠ [] ∧ CR ∉ l ∧ LF ∉ l

/-- "name:value" where the name is not empty and has no blank or colon in it. -/
def IsField (l : Bytes) : Prop :=
  IsLine l ∧ ∃ name value, l = name ++ COLON :: value ∧ name ≠ [] ∧ ∀ c ∈ name, c ≠ COLON ∧ isBlank c = false

/-- Only fields, and then one blank line that ends the block. -/
inductive Fields : Bytes → Prop where
  | done (b : Bytes) : IsBreak b → Fields b
  | field (l b rest : Bytes) : IsField l → IsBreak b → Fields rest → Fields (l ++ b ++ rest)

theorem cutLine_spec (s l r : Bytes) (h : cutLine s = some (l, r)) : s = l ++ LF :: r ∧ LF ∉ l := by
  induction s generalizing l with
  | nil => simp [cutLine] at h
  | cons c s ih =>
    simp only [cutLine] at h
    split at h
    · rename_i hc; cases h; simp [hc]
    · rename_i hc
      rcases hq : cutLine s with _ | ⟨l', r'⟩
      · simp [hq] at h
      · simp only [hq, Option.map_some, Option.some.injEq, Prod.mk.injEq] at h
        obtain ⟨rfl, rfl⟩ := h
        obtain ⟨h1, h2⟩ := ih l' hq
        subst h1
        exact ⟨rfl, by simp [h2, Ne.symm hc]⟩

/-- A raw line is its text plus an optional CR, so with the LF it is the text plus a line break. -/
theorem dropLastCR_spec (raw : Bytes) : ∃ b, IsBreak b ∧ raw ++ [LF] = dropLastCR raw ++ b := by
  unfold dropLastCR
  split
  · rename_i h
    obtain ⟨ys, rfl⟩ := List.getLast?_eq_some_iff.mp h
    exact ⟨[CR, LF], .inl rfl, by simp⟩
  · exact ⟨[LF], .inr rfl, rfl⟩

theorem dropLastCR_mem (raw : Bytes) (c : UInt8) (h : c ∈ dropLastCR raw) : c ∈ raw := by
  unfold dropLastCR at h
  split at h
  · exact List.dropLast_subset raw h
  · exact h

theorem colonFirst_spec (l : Bytes) (h : colonFirst l = true) :
    ∃ name value, l = name ++ COLON :: value ∧ ∀ c ∈ name, c ≠ COLON ∧ isBlank c = false := by
  induction l with
  | nil => simp [colonFirst] at h
  | cons c l ih =>
    by_cases hc : c = COLON
    · exact ⟨[], l, by simp [hc], by simp⟩
    · simp only [colonFirst, Bool.or_eq_true, beq_iff_eq, hc, false_or, Bool.and_eq_true, Bool.not_eq_true'] at h
      obtain ⟨name, value, rfl, hn⟩ := ih h.2
      exact ⟨c :: name, value, rfl, by simp only [List.mem_cons, forall_eq_or_imp]; exact ⟨⟨hc, h.1⟩, hn⟩⟩

theorem fieldOk_spec (l : Bytes) (hl : IsLine l) (h : fieldOk l = true) : IsField l := by
  simp only [fieldOk, Bool.and_eq_true, bne_iff_ne] at h
  obtain ⟨name, value, rfl, hn⟩ := colonFirst_spec l h.2
  refine ⟨hl, name, value, rfl, ?_, hn⟩
  rintro rfl; exact h.1 rfl

theorem check_fields (fuel : Nat) (s : Bytes) (h : check fuel false s = true) : Fields s := by
  induction fuel generalizing s with
  | zero => simp [check] at h
  | succ fuel ih =>
    simp only [check] at h
    split at h
    · cases h
    · rename_i raw rest hc
      obtain ⟨rfl, hlf⟩ := cutLine_spec _ _ _ hc
      obtain ⟨b, hb, he⟩ := dropLastCR_spec raw
      have hs : raw ++ LF :: rest = dropLastCR raw ++ b ++ rest := by rw [← he]; simp
      rw [hs]
      split at h
      · rename_i h0
        simp at h; subst h; rw [h0]; simpa using Fields.done b hb
      · rename_i h0
        split at h
        · cases h
        · rename_i hcr
          simp only [Bool.false_or, Bool.and_eq_true] at h
          exact .field _ _ _ (fieldOk_spec _ ⟨h0, hcr, fun hm => hlf (dropLastCR_mem _ _ hm)⟩ h.1) hb (ih _ h.2)

/-- Every accepted block is a request line, then only proper "name:value" lines, then one blank line at the very end.
So no header is hidden by a blank before its colon, by folding, by a lone CR or behind an early blank line. -/
theorem accepted_shape (s : Bytes) (h : wellFormed s = true) :
    ∃ l b rest, s = l ++ b ++ rest ∧ IsLine l ∧ IsBreak b ∧ Fields rest := by
  simp only [wellFormed, check] at h
  split at h
  · cases h
  · rename_i raw rest hc
    obtain ⟨hs, hlf⟩ := cutLine_spec _ _ _ hc
    obtain ⟨b, hb, he⟩ := dropLastCR_spec raw
    split at h
    · simp at h
    · rename_i h0
      split at h
      · cases h
      · rename_i hcr
        simp only [Bool.true_or, Bool.true_and] at h
        exact ⟨dropLastCR raw, b, rest, by rw [hs, ← he]; simp,
          ⟨h0, hcr, fun hm => hlf (dropLastCR_mem _ _ hm)⟩, hb, check_fields _ _ h⟩

end AmmarServer.HeaderBlock
