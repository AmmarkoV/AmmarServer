// cbmc: -DN=6 --unwind 8
/* Content-Length : only digits ( and surrounding blanks ) are accepted , and the value is exact.
   ( Overflow needs 20 digits , that is proven in Lean : proofs/lean/AmmarServer/Decimal.lean ) */
#include "common.h"
#include "header_analysis/post_header_analysis.c"
int main(void)
{
  INPUT(v,length);
  unsigned long out=0;
  if (ParseContentLengthValue(v,length,&out))
   {
     unsigned int i=nondet_uint(); ASSUME(i<length);
     PROVE( ( (v[i]>='0') && (v[i]<='9') ) || (v[i]==' ') || (v[i]=='\t') ,"digits and blanks only");
     unsigned long exact=0; unsigned int k;
     for (k=0; k<length; k++) { if (v[k]>='0') { exact=exact*10+(unsigned)(v[k]-'0'); } }
     PROVE(exact==out,"exact value");
   }
}
