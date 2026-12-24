#include "generic_header_tools.h"
#include "http_header_analysis.h"
#include "post_header_analysis.h"
#include "chunked_transfer.h"

#include "../tools/logs.h"
#include "../tools/http_tools.h"
#include "../stringscanners/postHeader.h"
#include "../stringscanners/httpHeader.h"
#include "../server_configuration.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CR 13
#define LF 10

int HTTPHeaderIsHEAD(char * request , unsigned int requestLength)
{
  if (requestLength<4) { return 0; }
  if ((request[0]=='H')&&(request[1]=='E')&&(request[2]=='A')&&(request[3]=='D'))
  {
    return 1;
  }
  return 0;
}

int HTTPHeaderIsPOST(char * request , unsigned int requestLength)
{
  if (requestLength<4) { return 0; }
  if ((request[0]=='P')&&(request[1]=='O')&&(request[2]=='S')&&(request[3]=='T'))
  {
    return 1;
  }
  return 0;
}

int HTTPHeaderIsGET(char * request , unsigned int requestLength)
{
  if (requestLength<3) { return 0; }
  if ((request[0]=='G')&&(request[1]=='E')&&(request[2]=='T'))
  {
    return 1;
  }
  return 0;
}

/*
void printNBytes(char * buf,unsigned int n)
{
  unsigned int i=0;
  for (i=0; i<n; i++)
  {
      fprintf(stderr,"%c",buf[i]);
  }
}*/





int HTTPHeaderScanForHeaderEndFromStart(char * request,unsigned int request_length,unsigned int *thisScanResult)
{
  /*  This call returns 1 when we find two subsequent newline characters
      which mark the ending of an HTTP header..! The function returns 1 or 0 ..! */
  if (request_length<4) { warningID(ASV_WARNING_BUFFER_UNDERFLOW); return 0; } // at least LF LF is expected :P

  //fprintf(stderr,"HTTPHeaderScanForHeaderEndFromStart: Checking if request with %u chars is complete .. ",request_length);
  unsigned int i=3;
  while (i<request_length)
   {
      if ( request[i]==LF )
       {
        if (i>=1) {
                    if (( request[i-1]==LF )&&( request[i]==LF ))
                     {
                      //fprintf(stderr,"it is ( ux @%u [ %d %d ] ) \n",i,request[i-1],request[i]);
                      *thisScanResult=i;
                      return i;
                     }
                  } /* unix 2x new line sequence */

        if (i>=3) {
                    if (( request[i-3]==CR )&&( request[i-2]==LF )&&( request[i-1]==CR )&&( request[i]==LF ))
                    {
                     //fprintf(stderr,"it is ( win @%u [ %d %d %d %d ] )\n",i,request[i-3],request[i-2],request[i-1],request[i]);
                     *thisScanResult=i;
                     return i;
                    }
                  } /* windows 2x new line sequence */
       }
     ++i;
   }

   //fprintf(stderr,"it isn't \n");
   return 0;
}





int HTTPHeaderScanForHeaderEndFromEnd(char * request,unsigned int dontSearchBefore,unsigned int request_length,unsigned int *thisScanResult)
{
  /*  This call returns 1 when we find two subsequent newline characters
      which mark the ending of an HTTP header..! The function returns 1 or 0 ..! */
  if (request_length<4) {  fprintf(stderr,"Header too small ( %u ) to check for an ending..!\n",request_length); return 0; } // at least LF LF is expected :P

  //fprintf(stderr,"HTTPHeaderScanForHeaderEndFromEnd: Checking if request with %u chars is complete .. ",request_length);
  unsigned int i=request_length-1;
  while (i>dontSearchBefore+1)
   {
      if ( request[i]==LF )
       {
        if (i>=1) {
                    if (( request[i-1]==LF )&&( request[i]==LF ))
                     {
                      //fprintf(stderr,"it is ( ux @%u [ %u %u ] ) \n",i,request[i-1],request[i]);
                      *thisScanResult=i;
                      return i;
                     }
                  } /* unix 2x new line sequence */

        if (i>=3) {
                    if (( request[i-3]==CR )&&( request[i-2]==LF )&&( request[i-1]==CR )&&( request[i]==LF ))
                    {
                     //fprintf(stderr,"it is ( win @%u [ %u %u %u %u ] )\n",i,request[i-3],request[i-2],request[i-1],request[i]);
                     *thisScanResult=i;
                     return i;
                    }
                  } /* windows 2x new line sequence */
       }
     --i;
   }

   //fprintf(stderr,"it isn't \n");
   return 0;
}


/*
  FIX (request smuggling) : "Content-Length : 5" ( a space before the colon ) , a value folded onto a second line or a
  field hidden behind a lone CR used to be skipped silently , so the body they announce was parsed as the next request on
  the connection. RFC 9112 ( 2.2 , 5.1 , 5.2 ) wants all of them answered with a 400. The block starts at the request line
  and ends with its blank line. Shared by the worker , the epoll fast path and API mode , and never writes.
*/
int HTTPHeaderBlockIsWellFormed(const char * header,unsigned int length)
{
  unsigned int lineStart=0,lineNumber=0;
  while (lineStart<length)
   {
     const char * line=header+lineStart;
     const char * lf=(const char *) memchr(line,LF,length-lineStart);
     if (lf==0) { return 0; }

     unsigned int size=(unsigned int) (lf-line); //without its line break
     lineStart+=size+1;
     if ( (size>0) && (line[size-1]==CR) ) { --size; }

     if (size==0) { return ( (lineNumber>0) && (lineStart==length) ); } //The blank line has to be the last one
     if (memchr(line,CR,size)!=0) { return 0; } //A CR that is not part of a line break

     if (lineNumber>0)
      {
        unsigned int i=0;
        while ( (i<size) && (line[i]!=':') && (line[i]!=' ') && (line[i]!='\t') ) { ++i; }
        if ( (i==0) || (i==size) || (line[i]!=':') ) { return 0; } //No name , no colon , or whitespace before it
      }
     ++lineNumber;
   }
  return 0; //No blank line
}


int clearHeader(struct HTTPHeader * hdr)
{
 //Clear incoming header structure..!
  memset ( hdr ,0 , sizeof(struct HTTPHeader) );
 return 1;
}

unsigned int _calculateRemainingDataLength(char * baseAddress,unsigned int baseAddressMemoryLength , char * whereWeAre)
{
  char * endAddress = baseAddress + baseAddressMemoryLength;
  if (whereWeAre >= endAddress)
  {
    AmmServer_Error("Something is wrong with addresses handed to _calculateRemainingDataLength, we are pointing %u bytes outside allocated memory..",(unsigned int ) (whereWeAre-endAddress));
    return 0;
  }

  return (unsigned int ) (endAddress-whereWeAre);
}



char * _recalculatePosition(const char * oldPosition,const char * oldBaseAddress,char *newAddress)
{
 if (oldPosition==0) { return 0; }

 return newAddress + (unsigned int) (oldPosition - oldBaseAddress);
}


int recalculateHeaderFieldsBasedOnANewBaseAddress(
                                                  char * oldBaseAddress,
                                                  struct HTTPTransaction * transaction
                                                  )
{
  fprintf(stderr,"recalculateHeaderFieldsBasedOnANewBaseAddress\n");

  if ( (transaction==0) || (transaction->incomingHeader.headerRAW==0) )
  {
   return 0;
  }

   char * newBaseAddress=transaction->incomingHeader.headerRAW ;
   transaction->incomingHeader.cookie             =  _recalculatePosition(transaction->incomingHeader.cookie            ,oldBaseAddress ,newBaseAddress);
   transaction->incomingHeader.host               =  _recalculatePosition(transaction->incomingHeader.host              ,oldBaseAddress ,newBaseAddress);
   transaction->incomingHeader.referer            =  _recalculatePosition(transaction->incomingHeader.referer           ,oldBaseAddress ,newBaseAddress);
   transaction->incomingHeader.eTag               =  _recalculatePosition(transaction->incomingHeader.eTag              ,oldBaseAddress ,newBaseAddress);
   transaction->incomingHeader.userAgent          =  _recalculatePosition(transaction->incomingHeader.userAgent         ,oldBaseAddress ,newBaseAddress);
   transaction->incomingHeader.contentType        =  _recalculatePosition(transaction->incomingHeader.contentType       ,oldBaseAddress ,newBaseAddress);
   transaction->incomingHeader.contentDisposition =  _recalculatePosition(transaction->incomingHeader.contentDisposition,oldBaseAddress ,newBaseAddress);
   transaction->incomingHeader.boundary           =  _recalculatePosition(transaction->incomingHeader.boundary          ,oldBaseAddress ,newBaseAddress);
   //FIX (use-after-free) : GETrequest also points inside headerRAW ( it is set by AnalyzeHTTPLineRequest() to the
   //query string right after the resource on the first line ) but it was never rebased here. A POST with a query
   //string ( e.g. "POST /form?a=1" ) and a body large enough to make growHeader() realloc headerRAW to a new
   //address left GETrequest pointing into the freed block , and finalizeGETData() then strnlen()'d it and
   //finalizeGenericGETField() wrote NUL bytes into it ( a heap write into freed memory ).
   transaction->incomingHeader.GETrequest         =  _recalculatePosition(transaction->incomingHeader.GETrequest        ,oldBaseAddress ,newBaseAddress);


   unsigned int i=0;
   for (i=0; i<transaction->incomingHeader.POSTItemNumber; i++)
   {
    if (transaction->incomingHeader.POSTItem[i].reallocateOnHeaderRAWResize)
    {
    transaction->incomingHeader.POSTItem[i].pointerStart       =  _recalculatePosition(transaction->incomingHeader.POSTItem[i].pointerStart       ,oldBaseAddress ,newBaseAddress);
    transaction->incomingHeader.POSTItem[i].pointerEnd         =  _recalculatePosition(transaction->incomingHeader.POSTItem[i].pointerEnd         ,oldBaseAddress ,newBaseAddress);
    transaction->incomingHeader.POSTItem[i].name               =  _recalculatePosition(transaction->incomingHeader.POSTItem[i].name               ,oldBaseAddress ,newBaseAddress);
    transaction->incomingHeader.POSTItem[i].value              =  _recalculatePosition(transaction->incomingHeader.POSTItem[i].value              ,oldBaseAddress ,newBaseAddress);
    transaction->incomingHeader.POSTItem[i].filename           =  _recalculatePosition(transaction->incomingHeader.POSTItem[i].filename           ,oldBaseAddress ,newBaseAddress);
    transaction->incomingHeader.POSTItem[i].contentDisposition =  _recalculatePosition(transaction->incomingHeader.POSTItem[i].contentDisposition ,oldBaseAddress ,newBaseAddress);
    transaction->incomingHeader.POSTItem[i].contentType        =  _recalculatePosition(transaction->incomingHeader.POSTItem[i].contentType        ,oldBaseAddress ,newBaseAddress);
    }
   }

   for (i=0; i<transaction->incomingHeader.GETItemNumber; i++)
   {
    if (transaction->incomingHeader.GETItem[i].reallocateOnHeaderRAWResize)
    {
    transaction->incomingHeader.GETItem[i].name       =  _recalculatePosition(transaction->incomingHeader.GETItem[i].name       ,oldBaseAddress ,newBaseAddress);
    transaction->incomingHeader.GETItem[i].value      =  _recalculatePosition(transaction->incomingHeader.GETItem[i].value      ,oldBaseAddress ,newBaseAddress);
    }
   }

   for (i=0; i<transaction->incomingHeader.COOKIEItemNumber; i++)
   {
    if (transaction->incomingHeader.COOKIEItem[i].reallocateOnHeaderRAWResize)
    {
    transaction->incomingHeader.COOKIEItem[i].name    =  _recalculatePosition(transaction->incomingHeader.COOKIEItem[i].name       ,oldBaseAddress ,newBaseAddress);
    transaction->incomingHeader.COOKIEItem[i].value   =  _recalculatePosition(transaction->incomingHeader.COOKIEItem[i].value      ,oldBaseAddress ,newBaseAddress);
    }
   }
   return 1;
}



/*
  FIX (valid uploads refused) : MAX_POST_TRANSACTION_SIZE limits the request BODY ( that is what ValidateParsedRequest()
  compares it to ) but the buffer , which holds header + body , was not allowed to be any bigger than that either. So a
  body that fit the limit by less than the size of its own header was accepted and then answered with a 400. The header
  ( and the framing of a chunked body ) now come on top of the limit.
*/
static unsigned int MaximumRequestBufferSize(const struct AmmServer_Instance * instance,const struct HTTPHeader * hdr)
{
  unsigned long maximum = instance->settings.MAX_POST_TRANSACTION_SIZE;
  if (hdr->headerRAWHeadSize!=0) { maximum += (unsigned long) hdr->headerRAWHeadSize+1; }
  if (hdr->chunked)              { maximum += (unsigned long) instance->settings.MAX_POST_TRANSACTION_SIZE/16 + 1024; }
  if (maximum>0xFFFFFF00UL)      { maximum  = 0xFFFFFF00UL; } //Sizes are unsigned int
  return (unsigned int) maximum;
}

int growHeader(struct HTTPTransaction * transaction)
{
 if (transaction==0)  { return 0; }
 if (transaction->incomingHeader.failed) { AmmServer_Error("Will not try to grow a failed Header \n"); return 0; }

  struct HTTPHeader * hdr =  &transaction->incomingHeader;
  if (hdr == 0 )      { AmmServer_Error("Cannot grow header on transaction with no header.."); return 0; }

  struct AmmServer_Instance * instance = transaction->instance;
  if (instance == 0 ) { AmmServer_Error("Cannot grow header on transaction with no registered server instance.."); return 0; }
  //---------------------------------------------------------------------------------------------------------------------------------

  //We need to remember our old address!
  //In case realloc changes our base address we will need to recalculate all of our pointers..
  char * oldHeaderAddress    = hdr->headerRAW;
  unsigned int oldHeaderSize = hdr->MAXheaderRAWSize;
  unsigned int maximumSize   = MaximumRequestBufferSize(instance,hdr);

  //The new wannabe header size is defined by our previous plus the growth step from our configurations
  unsigned int wannabeHeaderSize = hdr->MAXheaderRAWSize + HTTP_POST_GROWTH_STEP_REQUEST_HEADER;

  //If we know where we are headerd..
  if (hdr->headerRAWRequestedSize!=0)
  {
   //And if we are still under the maximum POST transaction header size
   if (hdr->headerRAWRequestedSize <= maximumSize)
   {
    wannabeHeaderSize = hdr->headerRAWRequestedSize ; // + transaction->incomingHeader.headerHeadSize;
   } else
   {
    AmmServer_Error(
                    "Configuration does not allow growing the incoming header accomodation memory any more ( now %u / limit %u )",
                    hdr->headerRAWRequestedSize,
                    maximumSize
                   );
    AmmServer_Error("This header should be probably handled by dumping to /tmp/files");
    hdr->dumpedToFile=1;
    return 0;
   }
  }


  //---------------------------------------------------------------------------------------------------------------------------------


  //First time we grow header ( means we are allocating it )
  if (oldHeaderAddress==0)
  {
    AmmServer_Success("First time to grow header..\n");

    hdr->headerRAW = (char * )  realloc (hdr->headerRAW , sizeof(char) * (wannabeHeaderSize+1) );
     if (hdr->headerRAW!=0 )
     {
       hdr->MAXheaderRAWSize = wannabeHeaderSize;
       memset(hdr->headerRAW,0,wannabeHeaderSize+1);
       return 1;
     } else
     {
       AmmServer_Error("Failed to allocate header space..!\n");
       return 0;
     }
  }


  //---------------------------------------------------------------------------------------------------------------------------------



 //There is still room for incrementing the size of the buffer
  if (hdr->MAXheaderRAWSize < maximumSize )
   {
     //We will not allow the header to be any more than our settings allow..!
     if (wannabeHeaderSize > maximumSize )
                { wannabeHeaderSize = maximumSize; }

     //We will not allow the header to be any more than our settings allow..!
     char  * newBuffer = (char * )  realloc (hdr->headerRAW , sizeof(char) * (wannabeHeaderSize+1) );
     if (newBuffer!=0 )
     {
       newBuffer[wannabeHeaderSize]=0; //First of all null terminate the new header space..
       hdr->headerRAW=newBuffer;
       hdr->MAXheaderRAWSize = wannabeHeaderSize;

       //Clean up new part of extra memory
       memset(newBuffer+oldHeaderSize,0,wannabeHeaderSize-oldHeaderSize);

       //In case realloc moved us to a new memory location we need to recalculate the header fields..
       if (oldHeaderAddress!=newBuffer)
       {
         recalculateHeaderFieldsBasedOnANewBaseAddress(oldHeaderAddress,transaction);
       }

       return 1;
     } else
     {
       AmmServer_Error("Failed to grow header , did we just run out of memory ?\n");
       AmmServer_Error("This header should be probably handled by dumping to /tmp/files");
       hdr->dumpedToFile=1;
     }
    } else
    {
      AmmServer_Error("Failed to grow header , we reached max header limit\n");
      AmmServer_Error("This header should be probably handled by dumping to /tmp/files");
      hdr->dumpedToFile=1;
    }

  return 0;
}





/*Record the HTTP header end ( the first blank line ) the first time it is visible. Later body bytes ( e.g. a multipart
  part's own blank line ) must never move it , so it is captured once.
  FIX (quadratic CPU DoS) : this used to search from the first byte after every recv(). It now resumes , the last 3 bytes
  already seen are only looked at again as the beginning of a CRLFCRLF.*/
static void LocateHeaderEnd(struct HTTPHeader * output)
{
  if (output->headerRAWHeadSize!=0) { return; }

  unsigned int from=(output->headerEndScanOffset>3) ? output->headerEndScanOffset-3 : 0;
  if (output->headerRAWSize<from+4) { return; }

  unsigned int headerEnd=0;
  if (HTTPHeaderScanForHeaderEndFromStart(output->headerRAW+from,output->headerRAWSize-from,&headerEnd))
     { output->headerRAWHeadSize=from+headerEnd; }
  output->headerEndScanOffset=output->headerRAWSize;
}

/*How many bytes of the request the line walker may look at right now.
  The only lines of a body it is needed for are the boundaries of a ( not chunked ) multipart POST. Chunk framing must never
  be run through AnalyzeHTTPLineRequest() , which would let body data overwrite request fields ( its boundaries are found
  after it is decoded ) , and there is nothing to find in any other body , so the walk ends with the header.
  Whether the request is chunked or has a boundary is known once the walk has passed all of its headers.*/
static unsigned int LineWalkerLimit(const struct HTTPHeader * output)
{
  unsigned int limit=output->headerRAWSize;
  if (limit>output->MAXheaderRAWSize) { limit=output->MAXheaderRAWSize; }

  if (output->headerRAWHeadSize==0) { return limit; }
  unsigned int headerLength=output->headerRAWHeadSize+1;
  if ( (output->requestType==POST) && (MASTER_ENABLE_POST) && (!output->chunked) && (output->boundary!=0) )
   {
     //Never past the body , what follows it is the next request and may well be a multipart POST with the same boundary
     if ( (limit>headerLength) && (output->ContentLength<limit-headerLength) ) { limit=headerLength+(unsigned int) output->ContentLength; }
     return limit;
   }

  return (limit>headerLength) ? headerLength : limit;
}

/*
  Feeds every complete line that has arrived to the line analyzers , called after every recv().

  FIX (request smuggling) : A CR ends a line and the LF after it was skipped along with it , but only if it had already
  arrived. When a recv() ended exactly between the two , the next call took the LF for the first character of the next
  header , "\nContent-Length: 40" was not recognized and the body was then served as a request of its own. Line breaks are
  now never part of a line , so it does not matter how a request is split.

  FIX (quadratic CPU DoS) : Every call also walked again from the start of the unfinished line , which for an upload
  without line breaks is all of its body. A 4MB upload in 1400 byte segments cost 10 seconds of CPU.
*/
int keepAnalyzingHTTPHeader(struct AmmServer_Instance * instance,struct HTTPTransaction * transaction)
{
  if (instance==0)          { return 0; }
  if (transaction==0)       { return 0; }

  struct HTTPHeader * output  = &transaction->incomingHeader;

  //We will not waste our time with failed requests..
  if (output->headerRAW==0)     { return 0; }
  if (output->headerRAWSize==0) { return 0; }

  if (output->headerRAWSize>output->MAXheaderRAWSize) { warningID(ASV_WARNING_REACHED_MAX_BUFFER_SIZE); }

  LocateHeaderEnd(output);

  unsigned int lineStart=output->parsingStartOffset;
  unsigned int position=(output->parsingResumeOffset>lineStart) ? output->parsingResumeOffset : lineStart;

  //The limit is asked for again on every byte because the line just analyzed may have changed it
  while (position<LineWalkerLimit(output))
   {
     char c = output->headerRAW[position];
     if ( (c==CR) || (c==LF) )
      {
        if (position>lineStart)
         {
           ++output->parsingCurrentLine;
           char * line=output->headerRAW+lineStart;
           unsigned int lineLength=position-lineStart;

           //Bytes after the header's blank line are body data , not request headers : a body line "Host:" / "Range:" /
           //"Transfer-Encoding:" must not be able to rewrite the request , so it only goes through the POST scanner.
           if ( (output->headerRAWHeadSize>0) && (lineStart>output->headerRAWHeadSize) )
            { AnalyzePOSTLineRequest(instance,output,line,lineLength,output->parsingCurrentLine); } else
            { AnalyzeHTTPLineRequest(instance,output,line,lineLength,output->parsingCurrentLine,instance->webserver_root); }
         }
        lineStart=position+1;
      }
     ++position;
   }

  output->parsingStartOffset=lineStart;
  output->parsingResumeOffset=position;
  return 1;
}

/*
   The purpose of this function is dual , to findout if HTTPReceive can
*/
int HTTPRequestIsComplete(struct AmmServer_Instance * instance,struct HTTPTransaction * transaction)
{
  if ( (transaction->incomingHeader.requestType == POST) && (transaction->incomingHeader.chunked) )
  {
     LocateHeaderEnd(&transaction->incomingHeader);
     if (transaction->incomingHeader.headerRAWHeadSize==0) { return 0; } //Header is still arriving

     unsigned int headerLength=transaction->incomingHeader.headerRAWHeadSize+1;
     if (transaction->incomingHeader.headerRAWSize<=headerLength) { return 0; } //No chunk data yet

     char * body=transaction->incomingHeader.headerRAW+headerLength;
     unsigned int bodyLength=transaction->incomingHeader.headerRAWSize-headerLength;
     unsigned int decodedSize=0;

     //FIX (quadratic CPU DoS) : resumes after the last complete chunk , this used to walk all of them on every recv()
     enum HTTPChunkedScanResult scanResult=HTTPChunkedBodyScanResume(
                                                                      body,
                                                                      bodyLength,
                                                                      instance->settings.MAX_POST_TRANSACTION_SIZE,
                                                                      &transaction->incomingHeader.chunkedScanOffset,
                                                                      &transaction->incomingHeader.chunkedScanDecoded,
                                                                      &decodedSize
                                                                    );

     if (scanResult==HTTP_CHUNKED_COMPLETE) { return 1; }

     if (scanResult==HTTP_CHUNKED_ERROR_BAD)
      {
        AmmServer_Warning("Malformed chunked request body\n");
        transaction->incomingHeader.failed=1;
        transaction->incomingHeader.errorResponseCode=400;
        transaction->incomingHeader.keepalive=0;
        return 1;
      }

     if (scanResult==HTTP_CHUNKED_ERROR_TOO_BIG)
      {
        AmmServer_Warning("Chunked request body exceeds the configured maximum transaction size\n");
        transaction->incomingHeader.failed=1;
        transaction->incomingHeader.errorResponseCode=413;
        transaction->incomingHeader.keepalive=0;
        return 1;
      }

     //Incomplete : if the buffer is full and cannot grow any further we have to give up
     if (transaction->incomingHeader.headerRAWSize>=transaction->incomingHeader.MAXheaderRAWSize)
      {
        if ( (!instance->settings.ENABLE_POST) || (!MASTER_ENABLE_POST) ||
             (transaction->incomingHeader.MAXheaderRAWSize>=MaximumRequestBufferSize(instance,&transaction->incomingHeader)) )
         {
           AmmServer_Warning("Chunked request body does not fit in the maximum transaction size\n");
           transaction->incomingHeader.failed=1;
           transaction->incomingHeader.errorResponseCode=413;
           transaction->incomingHeader.keepalive=0;
           return 1;
         }
      }

     return 0;
  }

  if (transaction->incomingHeader.requestType == POST)
  {
     //POST Requests have a Content-Length , and we detect their end using that..
     //headerRAWHeadSize is normally already captured by keepAnalyzingHTTPHeader()
     LocateHeaderEnd(&transaction->incomingHeader);

     //Never decide completion before the header's terminating blank line exists.
     //Without it httpHeaderLength is 0 and a Content-Length equal to the bytes
     //received so far made an unterminated header look complete ( request desync ).
     if (transaction->incomingHeader.headerRAWHeadSize==0) { return 0; }

     //headerRAWHeadSize is the *index* of the header's final LF (that is why
     //POSTrequestBody is headerRAW+headerRAWHeadSize+1), so the header is one
     //byte longer than it.  Using it as a length made us stop one byte short of
     //the request: harmless when the connection closes after the reply, but on a
     //keep-alive connection that byte stayed in the socket and was read as the
     //start of the next request ("Header too small ( 1 )" -> 400 -> close).
     unsigned int httpHeaderLength = transaction->incomingHeader.headerRAWHeadSize;
     if (httpHeaderLength>0) { httpHeaderLength+=1; }
     unsigned int totalHTTPRecvSize = transaction->incomingHeader.ContentLength + httpHeaderLength;

     #if DEBUG_MESSAGES //Once per recv() of every upload
     fprintf(stderr,"Our header content length is %lu , we got %u bytes at a buffer of %u bytes \n" , transaction->incomingHeader.ContentLength , transaction->incomingHeader.headerRAWSize , transaction->incomingHeader.MAXheaderRAWSize );
     #endif // DEBUG_MESSAGES
     if (transaction->incomingHeader.ContentLength> instance->settings.MAX_POST_TRANSACTION_SIZE)
     {
       fprintf(stderr,"Requested POST Size is too big calling it a day if we got the initial..!");
       transaction->incomingHeader.failed=1;
       transaction->incomingHeader.errorResponseCode=413;
       transaction->incomingHeader.keepalive=0;
       return 1;
     } else
     if (totalHTTPRecvSize >  transaction->incomingHeader.headerRAWSize )
     {
       #if DEBUG_MESSAGES //The rest of the body simply has not arrived yet , this is not something to warn about on every recv()
       AmmServer_Warning(
                          "Header needs more space ( Recvd = %u Bytes / Header size = %u Bytes / MAX allowed size = %u Bytes )..!",
                          totalHTTPRecvSize,
                          transaction->incomingHeader.headerRAWHeadSize ,
                          transaction->incomingHeader.MAXheaderRAWSize
                        );

       if ( (!instance->settings.ENABLE_POST)||(!MASTER_ENABLE_POST) )
          {
            AmmServer_Warning("POST functionality is not enabled in this build , so allocated space for header ( MAX_HTTP_REQUEST_HEADER )  is small , this explains what happened..!\n");
          } else
          {
            AmmServer_Warning("You might consider tuning your AMMSET_MAX_POST_TRANSACTION_SIZE parameter to increase it ..!\n");
          }
       #endif // DEBUG_MESSAGES

       transaction->incomingHeader.headerRAWRequestedSize = totalHTTPRecvSize;
       return 0;
     }

     return 1; //All of the body is here , maybe with the next request behind it ( see HTTPRequestLength )
  }


  //In other cases the request ends with the first blank line
  LocateHeaderEnd(&transaction->incomingHeader);
  return (transaction->incomingHeader.headerRAWHeadSize!=0);
}

unsigned int HTTPRequestLength(const struct HTTPHeader * request)
{
  if (request->headerRAWHeadSize==0) { return request->headerRAWSize; } //No header , nothing to tell apart

  unsigned long length=(unsigned long) request->headerRAWHeadSize+1;
  if (request->requestType==POST) //The only requests whose body we read , see ValidateParsedRequest()
   { length+=(request->chunked) ? (unsigned long) request->chunkedScanOffset : request->ContentLength; }

  return (length<request->headerRAWSize) ? (unsigned int) length : request->headerRAWSize;
}
