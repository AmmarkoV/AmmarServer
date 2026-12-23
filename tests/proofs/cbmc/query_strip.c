// cbmc: -DN=8 --unwind 10
/* The path ends at the first '#' or '?' , whichever comes first */
#include "common.h"
#include "tools/http_tools.c"
int main(void)
{
  STRING(s,length);
  ASSUME(length>0);
  unsigned int end=0;
  while ( (s[end]!=0) && (s[end]!='?') && (s[end]!='#') ) { ++end; }
  StripGETRequestQueryAndFragment(s,MAX_QUERY);
  PROVE(strlen(s)==end,"cut at the first ? or #");
}
