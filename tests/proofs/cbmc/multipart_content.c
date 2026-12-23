// cbmc: -DN=9 --unwind 12
/* A part's content ends exactly one line break before the first delimiter line */
#include "common.h"
#include "header_analysis/post_data.c"
int main(void)
{
  INPUT(p,length);
  char boundary[2]={nondet_char(),nondet_char()};
  unsigned int size=0,i,expected=0,found=0;
  for (i=0; (i+4<=length)&&(!found); i++)
   {
     if ( (p[i]=='-') && (p[i+1]=='-') && (p[i+2]==boundary[0]) && (p[i+3]==boundary[1]) && ( (i==0) || (p[i-1]=='\n') ) )
      { found=1; expected=i; if (i>0) { --expected; if ( (expected>0) && (p[expected-1]=='\r') ) { --expected; } } }
   }
  int result=findPartContentSize(p,length,boundary,2,&size);
  PROVE((result!=0)==(found!=0),"found exactly when there is a delimiter line");
  if (result) { PROVE(size==expected,"one line break is removed and nothing else"); }
}
