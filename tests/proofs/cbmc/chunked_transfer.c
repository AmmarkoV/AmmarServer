// cbmc: -DN=5 --unwind 7
/* Scanner and decoder never leave the body, agree with each other, and respect the size limit.
   A body that arrives in pieces is not refused before it is complete. */
#include "common.h"
#include "header_analysis/chunked_transfer.c"
int main(void)
{
  INPUT(body,length);
  unsigned long limit=nondet_ulong();
  unsigned int scanned=0,decoded=0;

  //What has arrived so far of a body that turns out to be valid must never be refused
  unsigned int arrived=nondet_uint(); ASSUME(arrived<=length);
  enum HTTPChunkedScanResult early=HTTPChunkedBodyScan(body,arrived,limit,&scanned);
  enum HTTPChunkedScanResult a=HTTPChunkedBodyScan(body,length,limit,&scanned);
  enum HTTPChunkedScanResult b=HTTPChunkedBodyDecode(body,length,limit,&decoded);
  PROVE(a==b,"scan and decode agree");
  if (a==HTTP_CHUNKED_COMPLETE)
   {
     PROVE( (early==HTTP_CHUNKED_INCOMPLETE) || (early==HTTP_CHUNKED_COMPLETE) ,"a prefix of a valid body is not refused");
     PROVE(scanned==decoded,"same decoded size");
     PROVE(scanned<=limit,"decoded size within the limit");
     PROVE(scanned<length,"decoded size smaller than the input");
   }
}
