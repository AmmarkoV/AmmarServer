// cbmc: -DN=9 --unwind 11
/* The header terminator scans stay in bounds and only report a real terminator */
#include "common.h"
#include "header_analysis/generic_header_tools.c"
int main(void)
{
  INPUT(h,length);
  unsigned int first=0,last=0;
  int a=HTTPHeaderScanForHeaderEndFromStart(h,length,&first);
  int b=HTTPHeaderScanForHeaderEndFromEnd(h,0,length,&last);
  if (a) { PROVE( (first<length) && (h[first]=='\n') && ( (h[first-1]=='\n') || ( (h[first-1]=='\r') && (h[first-2]=='\n') && (h[first-3]=='\r') ) ) ,"real terminator"); }
  if (a) { PROVE( b && (first<=last) ,"both directions find one"); }
}
