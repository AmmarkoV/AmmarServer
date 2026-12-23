// cbmc: -DN=6 --unwind 9
/* Replacing a placeholder in a page : exact result , exact length , NUL terminated , inside the ( re )allocation */
#include "common.h"
#include <stdlib.h>
#include "AString/AString.c"
int main(void)
{
  STRING(text,length);
  char * page=malloc(length+1); ASSUME(page!=0); unsigned int i;
  for (i=0; i<=length; i++) { page[i]=text[i]; }
  char value[4]={nondet_char(),nondet_char(),nondet_char(),0}; ASSUME( (value[0]!='$') && (value[1]!='$') && (value[2]!='$') );
  struct AmmServer_MemoryHandler mh={0}; mh.content=page; mh.contentSize=length; mh.contentCurrentLength=length;
  unsigned int v=strlen(value),at=0;
  while ( (at<length) && !( (text[at]=='$') && (text[at+1]=='x') ) ) { ++at; }
  int ok=astringInjectDataToMemoryHandler(&mh,"$x",value);
  PROVE((!ok)||(at<length),"only when the placeholder is there");
  if (ok)
   {
     PROVE(mh.contentCurrentLength==length-2+v,"length");
     PROVE(mh.content[mh.contentCurrentLength]==0,"terminated");
     unsigned int k=nondet_uint(); ASSUME(k<mh.contentCurrentLength);
     char expected=(k<at) ? text[k] : ( (k<at+v) ? value[k-at] : text[k-v+2] );
     PROVE(mh.content[k]==expected,"content");
   }
}
