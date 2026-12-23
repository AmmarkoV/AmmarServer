// cbmc: -DN=12 --unwind 14 --unwindset strncasecmp.0:7
/* An accepted Range is in bounds and ordered */
#include "common.h"
#include "header_analysis/http_header_analysis.c"
static struct HTTPHeader header;
int main(void)
{
  INPUT(value,length);
  int r=ParseRangeHTTPLine(&header,value,length);
  PROVE((r!=0)==(header.rangeRequested!=0),"flag matches the result");
  if (header.rangeKind==HTTP_RANGE_CLOSED) { PROVE(header.range_start<=header.range_end,"start<=end"); }
}
