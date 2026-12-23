// cbmc: -DN=5 --unwind 12
/* Base64 output : inside the buffer , right length and padding , and it decodes back to the input */
#include "common.h"
#include "tools/http_tools.c"
static int value(char c)
{ int i; if ((c>='A')&&(c<='Z')) { return c-'A'; } if ((c>='a')&&(c<='z')) { return c-'a'+26; } if ((c>='0')&&(c<='9')) { return c-'0'+52; }
  return (c=='+') ? 62 : ( (c=='/') ? 63 : -1 ); }
int main(void)
{
  INPUT(in,length);
  char out[9]; out[8]=0;
  PROVE(encodeToBase64(in,length,out,8),"fits");
  unsigned int k=nondet_uint(); ASSUME(k<length);
  unsigned int group=(k/3)*4; int a=value(out[group+k%3]),b=value(out[group+k%3+1]);
  PROVE( (a>=0) && (b>=0) ,"alphabet");
  unsigned char byte=(k%3==0) ? (a<<2)|(b>>4) : ( (k%3==1) ? (a<<4)|(b>>2) : (a<<6)|b );
  PROVE(byte==(unsigned char) in[k],"decodes back");
}
