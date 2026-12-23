/-! Model of `ParseRangeNumber` (http_header_analysis.c) and the digit loop of `ParseContentLengthValue`
(post_header_analysis.c): decimal digits into an `unsigned long`, refusing anything else and any overflow. -/
namespace AmmarServer.Decimal

def maxULong : Nat := 2^64 - 1

def isDigit (c : UInt8) : Bool := 48 ≤ c.toNat && c.toNat ≤ 57

/-- The C loop, with the C overflow test `result > (ULONG_MAX - digit) / 10`. -/
def loop : List UInt8 → Nat → Option Nat
  | [], result => some result
  | c :: rest, result =>
    if isDigit c then
      let digit := c.toNat - 48
      if result > (maxULong - digit) / 10 then none
      else loop rest (result * 10 + digit)
    else none

def parse (s : List UInt8) : Option Nat := if s.isEmpty then none else loop s 0

/-- The number the digits stand for, with no machine limits. -/
def value : List UInt8 → Nat → Nat
  | [], acc => acc
  | c :: rest, acc => value rest (acc * 10 + (c.toNat - 48))

theorem value_ge (s : List UInt8) (acc : Nat) : acc ≤ value s acc := by
  induction s generalizing acc with
  | nil => simp [value]
  | cons c rest ih => have := ih (acc * 10 + (c.toNat - 48)); simp only [value]; omega

/-- For a string of any length: the loop succeeds exactly when every byte is a digit and the number fits an
`unsigned long`, and then the result is that number. So it never wraps and never refuses a number that fits. -/
theorem loop_spec (s : List UInt8) (acc : Nat) (h : acc ≤ maxULong) (n : Nat) :
    loop s acc = some n ↔ (s.all isDigit = true ∧ value s acc = n ∧ n ≤ maxULong) := by
  induction s generalizing acc with
  | nil => simp only [loop, value, List.all_nil, Option.some.injEq]; constructor
           · intro e; subst e; exact ⟨trivial, rfl, h⟩
           · intro e; exact e.2.1
  | cons c rest ih =>
    simp only [loop, value, List.all_cons, Bool.and_eq_true]
    by_cases hd : isDigit c = true
    · have hr : c.toNat - 48 ≤ 9 := by simp [isDigit] at hd; omega
      simp only [hd, ite_true, true_and]
      by_cases ho : acc > (maxULong - (c.toNat - 48)) / 10
      · simp only [ho, ite_true]
        constructor
        · intro e; cases e
        · intro ⟨_, e, le⟩
          have := value_ge rest (acc * 10 + (c.toNat - 48))
          simp only [maxULong] at *; omega
      · simp only [ho, ite_false]
        exact ih _ (by simp only [maxULong] at *; omega)
    · simp [hd]

theorem parse_spec (s : List UInt8) (n : Nat) :
    parse s = some n ↔ (s ≠ [] ∧ s.all isDigit = true ∧ value s 0 = n ∧ n ≤ maxULong) := by
  cases s with
  | nil => simp [parse]
  | cons c rest => simp [parse, loop_spec _ 0 (by simp [maxULong])]

end AmmarServer.Decimal
