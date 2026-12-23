/* The C half of tests/run_lean.sh : prints what the real library functions answer for every short string over an
   alphabet, for Compare.lean to check against the proven models. The sources are included so that static functions
   can be called. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>

//PathResolvesWithinDirectory() gets the paths as they are , only its final comparison is modelled
static char * same_path(const char * path,char * resolved) { return strcpy(resolved,path); }
#define realpath same_path
#include "tools/http_tools.c"
#undef realpath
#include "header_analysis/chunked_transfer.c"
#include "header_analysis/generic_header_tools.c"
#undef CR
#undef LF
#include "header_analysis/http_header_analysis.c"

static void answer_chunked(char * s,unsigned int length)
{
  unsigned int size=0,i;
  switch (HTTPChunkedBodyDecode(s,length,3,&size))
   {
     case HTTP_CHUNKED_INCOMPLETE    : puts("more"); break;
     case HTTP_CHUNKED_ERROR_BAD     : puts("bad");  break;
     case HTTP_CHUNKED_ERROR_TOO_BIG : puts("big");  break;
     case HTTP_CHUNKED_COMPLETE      : fputs("ok",stdout); for (i=0; i<size; i++) { printf("%02x",(unsigned char) s[i]); } puts(""); break;
   }
}
static void answer_decimal(char * s,unsigned int length)
{ unsigned long n=0; if (ParseRangeNumber(s,length,&n)) { printf("%lu\n",n); } else { puts("no"); } }
static void answer_header(char * s,unsigned int length) { puts(HTTPHeaderBlockIsWellFormed(s,length) ? "1" : "0"); }
static void answer_within(char * s,unsigned int length) { (void) length; puts(PathResolvesWithinDirectory("/a",s) ? "1" : "0"); }

static void every(void (*answer)(char *,unsigned int),const char * s,unsigned int at,unsigned int length,const char * alphabet)
{
  char copy[64]; memcpy(copy,s,at); copy[at]=0; //the decoder works in place
  if (at==length) { answer(copy,length); return; }
  for (const char * c=alphabet; *c!=0; c++) { copy[at]=*c; every(answer,copy,at+1,length,alphabet); }
}

static void group(const char * name,void (*answer)(char *,unsigned int),const char * prefix,const char * alphabet,unsigned int maximum)
{
  unsigned int n; const char * p;
  printf("= %s .",name); for (p=prefix; *p; p++) { printf("%02x",(unsigned char) *p); }
  printf(" ");           for (p=alphabet; *p; p++) { printf("%02x",(unsigned char) *p); }
  printf(" %u\n",maximum);
  for (n=0; n<=maximum; n++) { every(answer,prefix,strlen(prefix),strlen(prefix)+n,alphabet); }
}

int main(void)
{
  group("chunked",answer_chunked,"","01;\r\nx ",6);
  group("chunked",answer_chunked,"1\r\nx","01\r\n",8);
  group("chunked",answer_chunked,"2;a\r\nxy\r\n0\r\n","a\r\n",8);
  group("chunked",answer_chunked,"","09afAFgG/:@`",4);
  group("chunked",answer_chunked,"fffffffffffffff","0f\r\n",4);
  group("decimal",answer_decimal,"","0123456789 -+/:",4);
  group("decimal",answer_decimal,"1844674407370955161","0123456789a",3);
  group("header",answer_header,"","a: \r\n",7);
  group("header",answer_header,"a\r\nb:","a: \t\r\n",6);
  group("within",answer_within,"","/ab.",7);
  puts("end");
  return 0;
}
