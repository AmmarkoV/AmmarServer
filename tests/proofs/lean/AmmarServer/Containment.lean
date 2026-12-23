/-! Model of the final test of `PathResolvesWithinDirectory` (http_tools.c), on two paths `realpath()` returned:
the candidate starts with the root, and the root ends there or a '/' follows. -/
namespace AmmarServer.Containment

def slash : UInt8 := 47

/-- `strncmp(candidate,root,rootLen)==0` and `candidate[rootLen]` is NUL or '/'. -/
def within : List UInt8 → List UInt8 → Bool
  | [], [] => true
  | [], c :: _ => c == slash
  | _ :: _, [] => false
  | r :: root, c :: cand => r == c && within root cand

/-- What it is meant to decide: the candidate is the root, or the root followed by '/' and a rest. -/
theorem within_iff (root cand : List UInt8) :
    within root cand = true ↔ cand = root ∨ ∃ rest, cand = root ++ slash :: rest := by
  induction root generalizing cand with
  | nil => cases cand <;> simp [within]
  | cons r root ih =>
    cases cand with
    | nil => simp [within]
    | cons c cand =>
      simp only [within, Bool.and_eq_true, beq_iff_eq, ih, List.cons_append, List.cons.injEq]
      constructor
      · rintro ⟨rfl, h | ⟨t, h⟩⟩
        · exact .inl ⟨rfl, h⟩
        · exact .inr ⟨t, rfl, h⟩
      · rintro (⟨rfl, h⟩ | ⟨t, rfl, h⟩)
        · exact ⟨rfl, .inl h⟩
        · exact ⟨rfl, .inr ⟨t, h⟩⟩

/-- A sibling whose name merely starts with the root's ("/www" and "/wwwevil/x") is always refused. -/
theorem sibling_refused (root rest : List UInt8) (c : UInt8) (h : c ≠ slash) :
    within root (root ++ c :: rest) = false := by
  induction root with
  | nil => simp [within, h]
  | cons r root ih => simp [within, ih]

end AmmarServer.Containment
