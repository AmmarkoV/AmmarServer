// cbmc: -DN=6 --unwind 24
/* The Connection / Accept-Encoding value search finds a word exactly when it is there */
#include "common.h"
#include "tools/http_tools.c"
int main(void)
{
  INPUT(text,length);
  char word[3]={nondet_char(),nondet_char(),nondet_char()};
  unsigned int position=0,i,present=0;
  for (i=0; i+3<=length; i++)
   { if ( (toupper(text[i])==word[0]) && (toupper(text[i+1])==word[1]) && (toupper(text[i+2])==word[2]) ) { present=1; } }
  PROVE( (stristr2Caps(text,length,word,3,&position)!=0)==(present!=0) ,"found exactly when present");
}
