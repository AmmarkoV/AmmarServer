import AmmarServer.Chunked
import AmmarServer.Containment
import AmmarServer.Decimal
import AmmarServer.HeaderBlock

/-! Lists what each main theorem rests on, for tests/run_lean.sh to check. -/
#print axioms AmmarServer.Chunked.decode_encode
#print axioms AmmarServer.Chunked.decode_within_limit
#print axioms AmmarServer.Chunked.answer_is_final
#print axioms AmmarServer.Chunked.partial_body_not_refused
#print axioms AmmarServer.HeaderBlock.accepted_shape
#print axioms AmmarServer.Decimal.parse_spec
#print axioms AmmarServer.Containment.within_iff
#print axioms AmmarServer.Containment.sibling_refused
