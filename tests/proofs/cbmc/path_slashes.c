// cbmc: -DN=8 --unwind 10
/* No "//" is left, and nothing but slashes is removed */
#include "common.h"
#include "tools/http_tools.c"
int main(void)
{
  STRING(s,length);
  char before[N]; unsigned int i,j=0;
  for (i=0; i<=length; i++) { before[i]=s[i]; }
  ReducePathSlashes_Inplace(s);
  for (i=0; i<=length; i++)
   {
     if ( (before[i]=='/') && (before[i+1]=='/') ) { continue; } //dropped , the last slash of a run stays
     PROVE(s[j]==before[i],"exactly the repeated slashes are removed");
     if (before[i]==0) { break; }
     ++j;
   }
}
