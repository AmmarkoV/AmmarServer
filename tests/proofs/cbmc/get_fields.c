// cbmc: -DN=5 --unwind 7 --unwindset wipeGETData.0:200
/* Query string fields point inside the query and are NUL terminated. One byte after the query is writable ,
   as it is in the request buffer ( the NUL ProcessFirstHTTPLine() put there ). */
#include "common.h"
#include "header_analysis/get_data.c"
static struct HTTPHeader header;
int main(void)
{
  STRING(query,length);
  unsigned int number=0,i;
  finalizeGenericGETField(&header,header.GETItem,&number,query,length);
  PROVE(number<=N,"no more fields than bytes");
  for (i=0; i<number; i++)
   {
     struct GETRequestContent * f=&header.GETItem[i];
     PROVE( (f->name!=0) && (f->value!=0) ,"no null pointers");
     PROVE( (f->name>=query) && (f->value>f->name) && (f->value+f->valueSize<=query+length) ,"inside the query");
     PROVE( (f->name[f->nameSize]==0) && (f->value[f->valueSize]==0) ,"terminated");
   }
}
