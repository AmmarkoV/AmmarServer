#include "chunked_transfer.h"

#include <string.h>
#include <ctype.h>

/*
   Chunked framing ( RFC 9112 section 7.1 ) :

     chunk-size [ chunk-ext ] CRLF
     chunk-data CRLF
     ...
     0 [ chunk-ext ] CRLF
     trailer-part
     CRLF

   The scanner is incremental : it is called after every recv() with whatever
   bytes have arrived so far.  It never writes , so an incomplete request can
   be re-scanned , and it can resume after the last chunk that has completely
   arrived ( HTTPChunkedBodyScanResume ) so a long body is walked only once.
   What can not be resumed , a chunk-size line and the trailer section , is
   limited in size instead.  The decoder runs once , after the scanner has said COMPLETE ,
   and compacts the payload down over the framing in place.
*/

#define MAX_CHUNK_SIZE_LINE 4096
#define MAX_TRAILER_SECTION 8192

static int HexValue(unsigned char c)
{
  if ( (c>='0') && (c<='9') ) { return c-'0'; }
  if ( (c>='a') && (c<='f') ) { return 10+(c-'a'); }
  if ( (c>='A') && (c<='F') ) { return 10+(c-'A'); }
  return -1;
}

/*Consume a chunk-size line ( size + optional extensions + EOL).
  Returns 1=ok , 0=need more data , -1=malformed , -2=too big.*/
static int ParseChunkSizeLine(
                               const char * body,
                               unsigned int bodyLength,
                               unsigned int * position,
                               unsigned long maxDecodedSize,
                               unsigned long decodedSoFar,
                               unsigned long * chunkSize
                             )
{
  unsigned int pos=*position;
  unsigned long size=0;
  unsigned int digits=0;

  while (pos<bodyLength)
   {
     int value=HexValue((unsigned char) body[pos]);
     if (value<0) { break; }
     if (size > ((((unsigned long)-1)-15)/16)) { return -1; }
     size=(size*16)+(unsigned long) value;
     ++digits;
     ++pos;
   }

  //FIX : a recv() that ended exactly between two chunks was answered with a 400 , most clients send one chunk per write
  if ( (digits==0) && (pos>=bodyLength) ) { return 0; }
  if (digits==0) { return -1; }

  //FIX (request smuggling) : anything may not follow the digits , "0x5" used to be read as a size of 0 with the rest
  //ignored , which ends the body early and leaves the real one to be parsed as the next request.
  if ( (pos<bodyLength) && (body[pos]!=';') && (body[pos]!=' ') && (body[pos]!='\t') && (body[pos]!='\r') && (body[pos]!='\n') ) { return -1; }

  //Chunk extensions ( anything between ';' and the end of the line ) are ignored
  while ( (pos<bodyLength) && (body[pos]!='\r') && (body[pos]!='\n') ) { ++pos; }
  if (pos-*position>MAX_CHUNK_SIZE_LINE) { return -1; } //Nobody needs this , and it would be read again on every recv()
  if (pos>=bodyLength) { return 0; } //The EOL itself has not arrived yet

  if (body[pos]=='\r')
   {
     if (pos+1>=bodyLength) { return 0; }
     if (body[pos+1]!='\n') { return -1; }
     pos+=2;
   } else
   {
     ++pos; //Bare LF tolerance
   }

  if ( (size>maxDecodedSize) || (decodedSoFar>maxDecodedSize-size) ) { return -2; }

  *position=pos;
  *chunkSize=size;
  return 1;
}

/*Consume the trailer section after the zero chunk.
  Returns 1=ok , 0=need more data , -1=malformed.*/
static int FindTrailerSectionEnd(const char * body,unsigned int bodyLength,unsigned int * position)
{
  unsigned int pos=*position;

  //An empty trailer section is just one blank line ( CRLF or LF )
  if (pos>=bodyLength) { return 0; }
  if (body[pos]=='\r')
   {
     if (pos+1>=bodyLength) { return 0; }
     if (body[pos+1]!='\n') { return -1; }
     *position=pos+2;
     return 1;
   }
  if (body[pos]=='\n') { *position=pos+1; return 1; }

  while (pos<bodyLength)
   {
     unsigned int lineStart=pos;
     while ( (pos<bodyLength) && (body[pos]!='\r') && (body[pos]!='\n') ) { ++pos; }
     if (pos>=bodyLength) { return 0; }

     if (pos==lineStart)
      { //Blank line ends the trailer section
        if (body[pos]=='\r')
         {
           if (pos+1>=bodyLength) { return 0; }
           if (body[pos+1]!='\n') { return -1; }
           pos+=2;
         } else
         { ++pos; }
        *position=pos;
        return 1;
      }

     if (body[pos]=='\r')
      {
        if (pos+1>=bodyLength) { return 0; }
        if (body[pos+1]!='\n') { return -1; }
        pos+=2;
      } else
      { ++pos; }
   }

  return 0;
}

static int ParseTrailerSection(const char * body,unsigned int bodyLength,unsigned int * position)
{
  unsigned int start=*position;
  int res=FindTrailerSectionEnd(body,bodyLength,position);

  //Measured the same way whether it has all arrived or not , so how the body is split does not change the answer
  unsigned int seen=((res==1) ? *position : bodyLength)-start;
  if ( (res!=-1) && (seen>MAX_TRAILER_SECTION) ) { return -1; }
  return res;
}

/*Shared walker.  writeBody==0 means scan only ; otherwise decoded bytes are
  copied down ( write pointer never overtakes the read pointer ).
  resumeOffset/resumeDecoded ( both or neither ) are where to start and get
  moved past every chunk that has completely arrived , and past the trailers
  once the body is complete.*/
static enum HTTPChunkedScanResult WalkChunkedBody(
                                                   char * writeBody,
                                                   const char * body,
                                                   unsigned int bodyLength,
                                                   unsigned long maxDecodedSize,
                                                   unsigned int * resumeOffset,
                                                   unsigned int * resumeDecoded,
                                                   unsigned int * decodedSize
                                                 )
{
  unsigned int readPos=(resumeOffset!=0) ? *resumeOffset : 0;
  unsigned int writePos=0;
  unsigned long decoded=(resumeDecoded!=0) ? *resumeDecoded : 0;

  for (;;)
   {
     if (resumeOffset!=0)  { *resumeOffset=readPos; }
     if (resumeDecoded!=0) { *resumeDecoded=(unsigned int) decoded; }

     unsigned long chunkSize=0;
     int res=ParseChunkSizeLine(body,bodyLength,&readPos,maxDecodedSize,decoded,&chunkSize);
     if (res==0) { return HTTP_CHUNKED_INCOMPLETE; } else
     if (res==-1) { return HTTP_CHUNKED_ERROR_BAD; } else
     if (res==-2) { return HTTP_CHUNKED_ERROR_TOO_BIG; }

     if (chunkSize==0)
      {
        res=ParseTrailerSection(body,bodyLength,&readPos);
        if (res==0) { return HTTP_CHUNKED_INCOMPLETE; } else
        if (res==-1) { return HTTP_CHUNKED_ERROR_BAD; }

        if (decodedSize!=0)  { *decodedSize=(unsigned int) decoded; }
        if (resumeOffset!=0) { *resumeOffset=readPos; } //Whatever follows is the next request
        return HTTP_CHUNKED_COMPLETE;
      }

     //The chunk's data must be fully here before we can move past it
     if ( (bodyLength-readPos)<chunkSize ) { return HTTP_CHUNKED_INCOMPLETE; }

     if (writeBody!=0)
      {
        if (writePos!=(unsigned int) readPos)
         { memmove(writeBody+writePos,body+readPos,(size_t) chunkSize); }
        writePos+=(unsigned int) chunkSize;
      }
     readPos+=(unsigned int) chunkSize;
     decoded+=chunkSize;

     //CRLF after the chunk data
     if (readPos>=bodyLength) { return HTTP_CHUNKED_INCOMPLETE; }
     if (body[readPos]=='\r')
      {
        if (readPos+1>=bodyLength) { return HTTP_CHUNKED_INCOMPLETE; }
        if (body[readPos+1]!='\n') { return HTTP_CHUNKED_ERROR_BAD; }
        readPos+=2;
      } else
     if (body[readPos]=='\n') { ++readPos; } else
                              { return HTTP_CHUNKED_ERROR_BAD; }
   }
}

enum HTTPChunkedScanResult HTTPChunkedBodyScan(
                                                const char * body,
                                                unsigned int bodyLength,
                                                unsigned long maxDecodedSize,
                                                unsigned int * decodedSize
                                              )
{
  if (body==0) { return HTTP_CHUNKED_ERROR_BAD; }
  return WalkChunkedBody(0,body,bodyLength,maxDecodedSize,0,0,decodedSize);
}

enum HTTPChunkedScanResult HTTPChunkedBodyScanResume(
                                                      const char * body,
                                                      unsigned int bodyLength,
                                                      unsigned long maxDecodedSize,
                                                      unsigned int * resumeOffset,
                                                      unsigned int * resumeDecoded,
                                                      unsigned int * decodedSize
                                                    )
{
  if ( (body==0) || (resumeOffset==0) || (resumeDecoded==0) ) { return HTTP_CHUNKED_ERROR_BAD; }
  return WalkChunkedBody(0,body,bodyLength,maxDecodedSize,resumeOffset,resumeDecoded,decodedSize);
}

enum HTTPChunkedScanResult HTTPChunkedBodyDecode(
                                                  char * body,
                                                  unsigned int bodyLength,
                                                  unsigned long maxDecodedSize,
                                                  unsigned int * decodedSize
                                                )
{
  if (body==0) { return HTTP_CHUNKED_ERROR_BAD; }
  return WalkChunkedBody(body,body,bodyLength,maxDecodedSize,0,0,decodedSize);
}
