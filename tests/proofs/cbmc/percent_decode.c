// cbmc: -DN=9 --unwind 11
/* Decoding %XX in place stays inside the string, never grows it and never introduces a control character */
#include "common.h"
#include "tools/http_tools.c"
int main(void)
{
  STRING(s,length);
  unsigned int i;
  int clean=1; for (i=0; i<length; i++) { if (s[i]<' ') { clean=0; } }
  StripHTMLCharacters_Inplace(s,1);
  unsigned int after=strlen(s);
  PROVE(after<=length,"never grows");
  if (clean) { for (i=0; i<after; i++) { PROVE(s[i]>=' ',"no control character introduced"); } }
}
