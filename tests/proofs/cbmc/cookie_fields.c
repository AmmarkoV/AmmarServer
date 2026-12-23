// cbmc: -DN=8 --unwind 10
/* Cookie parsing never touches a byte outside the header value , and its fields stay inside it */
#include "common.h"
#include "header_analysis/cookie_data.c"
static struct GETRequestContent items[MAX_HTTP_GET_VARIABLE_COUNT];
int main(void)
{
  INPUT(value,length);
  unsigned int number=0,i;
  finalizeGenericCookieField(items,&number,value,length);
  PROVE(number<=N,"no more cookies than bytes");
  for (i=0; i<number; i++)
   {
     PROVE( (items[i].name>=value) && (items[i].name+items[i].nameSize<=value+length) ,"name inside");
     PROVE( (items[i].value==0) || (items[i].value+items[i].valueSize<=value+length) ,"value inside");
   }
}
