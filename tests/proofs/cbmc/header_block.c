// cbmc: -DN=8 --unwind 10
/* An accepted header block has only "name:value" lines, no lone CR, and exactly one blank line, at its end */
#include "common.h"
#include "header_analysis/generic_header_tools.c"
int main(void)
{
  INPUT(h,length);
  if (HTTPHeaderBlockIsWellFormed(h,length))
   {
     PROVE( (length>=2) && (h[length-1]=='\n') ,"ends in a line break");
     unsigned int i=nondet_uint(),c=nondet_uint(); ASSUME(i<length);
     if (h[i]=='\r') { PROVE( (i+1<length) && (h[i+1]=='\n') ,"no lone CR"); }
     if ( (h[i]=='\n') && (i+1<length) )
      { //i+1 starts a line
        PROVE( (h[i+1]!=' ') && (h[i+1]!='\t') ,"no folded line");
        if (h[i+1]=='\n') { PROVE(i+2==length,"blank line only at the end"); } else
        if (h[i+1]=='\r') { PROVE(i+3==length,"blank line only at the end"); } else
         {
           PROVE(h[i+1]!=':',"field name not empty");
           ASSUME( (c>i+1) && (c<length) && ( (h[c]==' ') || (h[c]=='\t') || (h[c]=='\n') ) );
           unsigned int k,colon=0;
           for (k=i+2; k<c; k++) { if (h[k]==':') { colon=1; } }
           PROVE(colon,"no whitespace or line break before the colon");
         }
      }
   }
}
