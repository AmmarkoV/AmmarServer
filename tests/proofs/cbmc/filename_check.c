// cbmc: -DN=9 --unwind 11
/* A path that starts with '/' and is accepted has no "..", no backslash and only printable ASCII */
#include "common.h"
#include "tools/http_tools.c"
int main(void)
{
  STRING(s,length);
  ASSUME(s[0]=='/');
  if (FilenameStripperOk(s))
   {
     unsigned int i=nondet_uint(); ASSUME(i<length);
     PROVE( (s[i]>=' ') && (s[i]<='~') && (s[i]!='\\') ,"printable , no backslash");
     PROVE(!( (s[i]=='.') && (s[i+1]=='.') ),"no ..");
   }
}
