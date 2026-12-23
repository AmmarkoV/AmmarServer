// cbmc: -DN=3 --unwind 10 --object-bits 10
/* Escaping never writes past the output , and leaves no quote , backslash or control character unescaped.
   ( the plain C path , the SSE2 one is compared against it by tests/benchmarks/json_escape ) */
#include "common.h"
#undef __SSE2__ //the plain C path
#include "tools/json_tools.c"
int main(void)
{
  INPUT(in,length);
  char outBuffer[9]; unsigned int size=nondet_uint(),i=0; ASSUME(size<=sizeof(outBuffer));
  char * out=outBuffer+(sizeof(outBuffer)-size);
  unsigned int written=AmmServer_JSONEscape(in,length,out,size);
  PROVE(written<=size,"fits");
  while (i<written)
   {
     PROVE( ((unsigned char) out[i]>=0x20) && (out[i]!='"') ,"nothing raw");
     if (out[i]=='\\') { PROVE(i+1<written,"complete escape"); i+=2; } else { ++i; }
   }
}
