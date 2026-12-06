/*
AmmarServer , HTTP Server Library

URLs: http://ammar.gr
Written by Ammar Qammaz a.k.a. AmmarkoV 2012

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#include "generic_header_tools.h"
#include "http_header_analysis.h"
#include "post_header_analysis.h"
#include "../network/file_server.h"
#include "../tools/http_tools.h"
#include "../tools/logs.h"
#include "../tools/time_provider.h"
#include "../server_configuration.h"
#include "../stringscanners/httpHeader.h"
#include "../stringscanners/firstLines.h"

#include "cookie_data.h"

#include <sys/types.h>
#include <sys/socket.h>
#include <errno.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CR 13
#define LF 10


void printRecvError()
{
switch (errno)
      {
        //case EAGAIN :
        case EWOULDBLOCK : warning("The socket is marked nonblocking and the receive operation would block, or a receive timeout had been set and the timeout expired before data was received. POSIX.1-2001 allows either error to be returned for this case, and does not require these constants to have the same value, so a portable application should check for both possibilities.");
        break;
        case EBADF : warning("The argument sockfd is an invalid descriptor."); break;
        case ECONNREFUSED : warning("A remote host refused to allow the network connection (typically because it is not running the requested service)."); break;
        case EFAULT : warning("The receive buffer pointer(s) point outside the process's address space.");  break;
        case EINTR : warning("The receive was interrupted by delivery of a signal before any data were available; see signal(7).");  break;
        case EINVAL : warning("Invalid argument passed.");  break;
        case ENOMEM : warning("Could not allocate memory for recvmsg()."); break;
        case ENOTCONN : warning("The socket is associated with a connection-oriented protocol and has not been connected (see connect(2) and accept(2))."); break;
        case ENOTSOCK : warning("The argument sockfd does not refer to a socket.");  break;
      };
}





int ProcessFirstHTTPLine(struct HTTPHeader * output,char * request,unsigned int request_length,const char * webserver_root)
{
     if (request_length<3)  { fprintf(stderr,"A very small first line \n "); return 0; }

      unsigned int requestType  = scanFor_firstLines(request,request_length);
      unsigned int s=3; //Initial position past GET/HEAD

      switch (requestType)
      {
       case FIRSTLINES_GET     :  output->requestType=GET;     s=3; break ;
       case FIRSTLINES_HEAD    :  output->requestType=HEAD;    s=4; break ;
       case FIRSTLINES_POST    :  output->requestType=POST;    s=4; break ;
       case FIRSTLINES_PUT     :  output->requestType=PUT;     s=3; break ;
       case FIRSTLINES_DELETE  :  output->requestType=DELETE;  s=6; break ;
       case FIRSTLINES_TRACE   :  output->requestType=TRACE;   s=5; break ;
       case FIRSTLINES_OPTIONS :  output->requestType=OPTIONS; s=7; break ;
       case FIRSTLINES_CONNECT :  output->requestType=CONNECT; s=7; break ;
       case FIRSTLINES_PATCH   :  output->requestType=PATCH;   s=5; break ;
      };

     // The firs line should contain the message type so .. lets see..!
     if (
          (output->requestType==GET) ||
          (output->requestType==HEAD) ||
          (output->requestType==POST) //POST REQUEST DOESNT REALLY BELONG HERE , BUT TO SAVE SPACE AND EFFORT IT IS TREATED LIKE GET/HEAD
        )
       { // A GET or HEAD Request..!
         while ( (s<request_length)&&(request[s]==' ') ) { ++s; }
         if (s>=request_length) { fprintf(stderr,"Error #1 with GET/HEAD request\n"); return 0;}
         unsigned int e=s;
         while ( (e<request_length)&&(request[e]!=' ') ) { ++e; }
         if (e>=request_length) { fprintf(stderr,"Error #2 with GET/HEAD request\n"); return 0;}
         request[e]=0; //Signal ending

         //The HTTP version token ( "HTTP/1.1" or "HTTP/1.0" ) follows the resource on this same line , and it
         //decides the keep-alive DEFAULT : HTTP/1.1 defaults to keep-alive unless the client explicitly asks to
         //close ( handled below in the Connection: header case ) , HTTP/1.0 defaults the other way - keep-alive
         //there is opt-in only. Seeding the correct default here ( instead of always defaulting to close , which
         //is what memset(...,0,...) on the transaction left it at before this ) matters : plenty of real
         //HTTP/1.1 clients rely on that spec default rather than sending an explicit Connection: keep-alive
         //header , and without this they got a fresh TCP connection - and full handshake - for every request.
         unsigned int versionStart=e+1;
         while ( (versionStart<request_length) && (request[versionStart]==' ') ) { ++versionStart; }
         unsigned int versionAvailable = (versionStart<request_length) ? (request_length-versionStart) : 0;

         output->httpVersionMajor=0;
         output->httpVersionMinor=9;
         int versionKnown=0;
         if ( (versionAvailable>=8) && (strncasecmp(request+versionStart,"HTTP/",5)==0) )
           {
             char * versionDigits=request+versionStart+5;
             if ( (versionStart+7<request_length) &&
                  (versionDigits[0]>='0') && (versionDigits[0]<='9') &&
                  (versionDigits[1]=='.') &&
                  (versionDigits[2]>='0') && (versionDigits[2]<='9') )
              {
                output->httpVersionMajor=(unsigned char)(versionDigits[0]-'0');
                output->httpVersionMinor=(unsigned char)(versionDigits[2]-'0');
                versionKnown=1;
              }
           }

         //HTTP/1.1 defaults to keep-alive , HTTP/1.0 defaults to close. Requests without a
         //recognisable version token keep the historical "keep-alive" default.
         if (versionKnown) { output->keepalive=(output->httpVersionMajor>1) || ((output->httpVersionMajor==1)&&(output->httpVersionMinor>=1)); }
                          else           { output->keepalive=1; }
         if (!KEEPALIVE_ENABLED) { output->keepalive=0; }

         //We move forward to the GET request , stripped will contain the stripped resource requested
         //after stripping GET Query and Fragment and raw html characters
         char * stripped = &request[s];

         //Absolute-form request target : GET http://host/path HTTP/1.1 ( RFC 7230 5.3.2 ) .
         //Strip scheme+authority so the rest of the pipeline only ever sees an origin-form path.
         if ( (strncasecmp(stripped,"http://",7)==0) || (strncasecmp(stripped,"https://",8)==0) )
           {
             unsigned int schemeLength=(strncasecmp(stripped,"https://",8)==0)?8:7;
             char * authority=stripped+schemeLength;
             char * split=authority;
             while ( (*split!=0) && (*split!='/') && (*split!='?') && (*split!='#') ) { ++split; }
             output->requestTargetWasAbsolute=1;
             if (*split=='/')
              {
                stripped=split;
              } else
             if ( (*split=='?') || (*split=='#') )
              { //No path component , only a query/fragment : synthesise "/<rest>" in the writable buffer
                size_t remaining=strlen(split);
                memmove(stripped+1,split,remaining+1);
                stripped[0]='/';
              } else
              {
                stripped[0]='/';
                stripped[1]=0;
              }
           }

         if (strlen(stripped)>=MAX_RESOURCE-2)
           {
             fprintf(stderr,"Warning : GET/HEAD request is too big , dropping request..! \n");
             output->requestType=BAD;
             return 0;
           } else
           {
             /*!Input String Verification from client
              Since this string will be passed to fopen this can be dangerous so we perform some
              security checks with FilenameStripperOk to make sure no escape characters subdirs out of
              public_html ( via public_html/../etc ) and overflows may happen..!
              Most of the functions are implemented in http_tools!
              The results are then copied to output->resource and output->verified_local_resource which contain
              the resource requested as the client stated it and as we verified for local filesystem..!
              */
             //In case we don't have any attributes ..
             output->GETrequest = 0;
             output->GETrequestSize = 0;

             //fprintf(stderr,CYAN "Processing query now \n" NORMAL);
             if ( StripGETRequestQueryAndFragment(stripped/*,output->GETquery*/,MAX_QUERY) )
               {
                 //Now we should be pointing to the correct place of headerRAW
                 output->GETrequest = stripped + strlen(stripped) +1 ;
                 output->GETrequestSize = strlen(output->GETrequest);
                 //fprintf(stderr,CYAN "GET request has payload\n" NORMAL);
                 //fprintf(stderr,CYAN "Found a query , %s ( size %u ) , resource is now %s \n" NORMAL,output->GETrequest, output->GETrequestSize ,stripped);
               }


             StripHTMLCharacters_Inplace(stripped,1 /* 1 = filter dangerous bytes , File Safety ON*/); // <- This call converts char sequences like %20 to " " but %00 becomes _00 ( instead of \0 ) , it HAS to be done before filename stripper to ensure string safety

             if (FilenameStripperOk(stripped))
              {
                //verified_local_resource is only MAX_FILE_PATH+1 bytes , but the length guard above
                //rejects on MAX_RESOURCE ( a larger , different limit ) , so webserver_root+stripped can
                //be far longer than this buffer. strncat's third argument is the number of bytes copied
                //FROM stripped , not the destination capacity , so passing MAX_FILE_PATH overflowed
                //verified_local_resource for any sufficiently long URL path ( remotely triggerable ,
                //pre-auth ). Reject anything that would not fit instead of overflowing.
                unsigned int rootLength=strlen(webserver_root);
                if ( (rootLength>=MAX_FILE_PATH) || (strlen(stripped)>=MAX_FILE_PATH-rootLength) )
                 {
                   fprintf(stderr,"Warning : resolved local path is too long , dropping request..! \n");
                   output->requestType=BAD;
                   return 0;
                 }
                strncpy(output->resource,stripped,MAX_RESOURCE);
                output->resource[MAX_RESOURCE]=0;
                strncpy(output->verified_local_resource,webserver_root,MAX_FILE_PATH);
                output->verified_local_resource[MAX_FILE_PATH]=0;
                strncat(output->verified_local_resource,stripped,MAX_FILE_PATH-rootLength-1);
                ReducePathSlashes_Inplace(output->verified_local_resource);
                return 1;
              } else
              {
                warningID(ASV_WARNING_UNRECOGNIZED_REQUEST);
                output->requestType=BAD;
                return 0;
              }
           }
         return 1;
       }

  return 0;
}


int ProcessAuthorizationHTTPLine(struct AmmServer_Instance * instance,struct HTTPHeader * output,char * request,unsigned int request_length,unsigned int * payload_pos)
{
        unsigned int payload_start = *payload_pos;
        //It is an authorization line , typically like ->  `Authorization: Basic YWRtaW46YW1tYXI=`
        /*
          FIX (header end detection) : This used to NUL terminate the credential in place , which overwrote the CR
          ending this line ( and trim_last_empty_chars() zeroed bytes as well ). If this was the last header line and
          the blank line after it arrived in a later recv() , the header end ( CRLFCRLF ) could no longer be found ,
          the same failure described in AnalyzePOSTLineRequest()'s boundary parsing. The buffer is now only read ,
          everything is bounded by request_length ( the length of this line , not including its CR/LF ).
          While here : the scheme is now actually checked to be "Basic" ( it used to blindly skip 5 characters ) and the
          credential is compared in constant time so response timing does not leak how much of it matched.
        */
        output->authorized=0;
        while ( (payload_start<request_length) && ( (request[payload_start]==' ') || (request[payload_start]=='\t') ) ) { ++payload_start; }
        if ( (request_length-payload_start<5) || (strncasecmp(request+payload_start,"Basic",5)!=0) ) { return 1; } //Not Basic auth , stays unauthorized
        payload_start+=5;
        while ( (payload_start<request_length) && ( (request[payload_start]==' ') || (request[payload_start]=='\t') ) ) { ++payload_start; }

        unsigned int payloadEnd = payload_start;
        while ( (payloadEnd<request_length) && (request[payloadEnd]!=' ') && (request[payloadEnd]!='\t') &&
                (request[payloadEnd]!='\r') && (request[payloadEnd]!='\n') && (request[payloadEnd]!=0) ) { ++payloadEnd; }
        unsigned int payloadLength = payloadEnd-payload_start;

        const char * expected = instance->settings.BASE64PASSWORD;
        unsigned int expectedLength = strlen(expected);
        if ( (payloadLength>0) && (payloadLength==expectedLength) )
         {
           //Constant time comparison ( for equal lengths , the length itself is not secret enough to matter here )
           unsigned char difference=0;
           unsigned int i=0;
           for (i=0; i<payloadLength; i++) { difference |= (unsigned char) (request[payload_start+i] ^ expected[i]); }
           output->authorized = (difference==0);
         }
    return 1;
}


static int ParseRangeNumber(const char * value,unsigned int length,unsigned long * output)
{
  if (length==0) { return 0; }
  unsigned long result=0;
  unsigned int i=0;
  for (i=0; i<length; i++)
   {
     if ( (value[i]<'0') || (value[i]>'9') ) { return 0; }
     unsigned long digit=(unsigned long)(value[i]-'0');
     if (result > ((((unsigned long)-1)-digit)/10)) { return 0; } //Overflow
     result=result*10+digit;
   }
  *output=result;
  return 1;
}

/*Parse `bytes=start-end` , `bytes=start-` or `bytes=-suffix`.
  Malformed specs and multiple ranges are ignored ( the request is served as a
  plain 200 ) , which RFC 7233 explicitly permits.  The value is only read ,
  never modified , so the header buffer stays intact.*/
static int ParseRangeHTTPLine(struct HTTPHeader * output,const char * value,unsigned int length)
{
  output->rangeRequested=0;
  output->rangeKind=HTTP_RANGE_NONE;
  output->range_start=0;
  output->range_end=0;

  unsigned int i=0;
  while ( (i<length) && ( (value[i]==' ') || (value[i]=='\t') ) ) { ++i; }
  // cppcheck-suppress knownConditionTrueFalse ; false positive , tests/test_ranges.py gets past this
  if ( (length-i)<6 ) { return 0; }
  if (strncasecmp(value+i,"bytes=",6)!=0) { return 0; }
  i+=6;
  while ( (i<length) && ( (value[i]==' ') || (value[i]=='\t') ) ) { ++i; }

  unsigned int specStart=i;
  while ( (i<length) && (value[i]!=',') ) { ++i; }
  if ( (i<length) && (value[i]==',') ) { return 0; } //Multiple ranges are not supported , ignore the header
  unsigned int specEnd=i;
  while ( (specEnd>specStart) && ( (value[specEnd-1]==' ') || (value[specEnd-1]=='\t') ) ) { --specEnd; }
  if (specEnd<=specStart) { return 0; }

  unsigned int dash=specStart;
  while ( (dash<specEnd) && (value[dash]!='-') ) { ++dash; }
  if (dash>=specEnd) { return 0; }

  unsigned int startLength=dash-specStart;
  unsigned int endLength=specEnd-dash-1;

  if (startLength==0)
   {
     //Suffix range : bytes=-N
     unsigned long suffix=0;
     if (!ParseRangeNumber(value+dash+1,endLength,&suffix)) { return 0; }
     output->rangeRequested=1;
     output->rangeKind=HTTP_RANGE_SUFFIX;
     output->range_start=suffix;
     return 1;
   }

  unsigned long start=0,end=0;
  if (!ParseRangeNumber(value+specStart,startLength,&start)) { return 0; }

  if (endLength==0)
   {
     output->rangeRequested=1;
     output->rangeKind=HTTP_RANGE_OPEN_ENDED;
     output->range_start=start;
     return 1;
   }

  if (!ParseRangeNumber(value+dash+1,endLength,&end)) { return 0; }
  if (start>end) { return 0; } //Invalid range , ignore it

  output->rangeRequested=1;
  output->rangeKind=HTTP_RANGE_CLOSED;
  output->range_start=start;
  output->range_end=end;
  return 1;
}




int AnalyzeHTTPLineRequest(
                            struct AmmServer_Instance * instance,
                            struct HTTPHeader * output,
                            char * request,
                            unsigned int request_length,
                            unsigned int lines_gathered,
                            const char * webserver_root
                          )
{
  /*
      This call fills in the output variable according to the line data held in the request string..!
      it is made to be called internally by AnalyzeHTTPHeader
  */
  //fprintf(stderr,"Analyzing HTTP Request : Line %u , `%s` \n",lines_gathered,request);

  if (lines_gathered==1)
   { //Process first line , GET / HEAD / POST etc ,  this is a pretty lengthy call so it is split in a seperate function
     return ProcessFirstHTTPLine(output,request,request_length,webserver_root);
   } else
   {
     unsigned int payload_start = 0;
     unsigned int requestType = scanFor_httpHeader(request,request_length);
     //fprintf(stderr,"Thinking about string (%s) starts with %c and %c  got back %u \n",request,request[0],request[1] , requestType);
     switch (requestType)
     {
        case HTTPHEADER_AUTHORIZATION :
         if ((instance->settings.PASSWORD_PROTECTION)&&(instance->settings.BASE64PASSWORD!=0))
         {
           payload_start+=strlen("AUTHORIZATION:");
           return ProcessAuthorizationHTTPLine(instance,output,request,request_length,&payload_start);
         }
        break;
        //--------------------------------------------------------------
        case HTTPHEADER_ACCEPT_ENCODING :
         payload_start+=strlen("ACCEPT-ENCODING:");
         if ( CheckHTTPHeaderCategory(request,request_length,"DEFLATE",&payload_start) ) { output->supports_compression=1; } else
                                                                                         {
                                                                                           output->supports_compression=0;
                                                                                           warning("We found an accept-encoding header , but not the deflate method..\n");
                                                                                         }
        break;
        //--------------------------------------------------------------
        case HTTPHEADER_COOKIE :
         payload_start+=strlen("COOKIE:");
         //output->cookieIndex=payload_start;
         output->cookie=request+payload_start;
         output->cookieLength = request_length-payload_start;
         finalizeCOOKIEData(output,output->cookie,output->cookieLength);
         return 1;
        break;
        //--------------------------------------------------------------
        case HTTPHEADER_CONNECTION :
         payload_start+=strlen("CONNECTION:");
         //keepalive's default was already seeded from the HTTP version in ProcessFirstHTTPLine() ; an explicit
         //Connection header , if present , always wins over that default in either direction.
         if (CheckHTTPHeaderCategory(request,request_length,"KEEP-ALIVE",&payload_start)) { output->keepalive=KEEPALIVE_ENABLED?1:0; /*fprintf(stderr,"KeepAlive is set\n");*/ return 1;}
         if (CheckHTTPHeaderCategory(request,request_length,"CLOSE",&payload_start))      { output->keepalive=0; /*fprintf(stderr,"KeepAlive is unset\n");*/ return 1;}

        break;
        //--------------------------------------------------------------
        case HTTPHEADER_HOST :
          payload_start+=strlen("HOST:");
          ++output->hostHeaderCount;
          //output->hostIndex=payload_start;
          output->host=request+payload_start;
          output->hostLength=request_length-payload_start;
          return 1;
        break;
        //--------------------------------------------------------------
        case HTTPHEADER_IF_NONE_MATCH :
         payload_start+=strlen("IF-NONE-MATCH:");
         //output->eTagIndex=payload_start;
         output->eTag=request+payload_start;
         output->eTagLength = request_length-payload_start;
         //Strip leading whitespace and the optional quotes around the entity-tag.
         //Every trim must be length-guarded : an empty value ( "If-None-Match: " )
         //used to underflow this unsigned length and index eTag[UINT_MAX] ( SIGSEGV ).
         while ( (output->eTagLength>0) && ( (output->eTag[0]==' ') || (output->eTag[0]=='\t') ) )
          { ++output->eTag; --output->eTagLength; }
         if ( (output->eTagLength>0) && (output->eTag[0]=='\"') ) { ++output->eTag; --output->eTagLength; }
         if ( (output->eTagLength>0) && (output->eTag[output->eTagLength-1]=='\"') ) { --output->eTagLength; }
         //fprintf(stderr,"IFNONEMATCH (%s) Provides ETag (%s, %u length ) \n",request,output->eTag,output->eTagLength);
         return 1;
        break;
        //--------------------------------------------------------------
        case HTTPHEADER_IF_MODIFIED_SINCE :
            payload_start+=strlen("IF-MODIFIED-SINCE:");
            if (ParseHTTPDate(request+payload_start,request_length-payload_start,&output->ifModifiedSince))
             { output->ifModifiedSinceSet=1; return 1; }
            return 0;
        break;
        //--------------------------------------------------------------
        case HTTPHEADER_IF_UNMODIFIED_SINCE :
            payload_start+=strlen("IF-UNMODIFIED-SINCE:");
            if (ParseHTTPDate(request+payload_start,request_length-payload_start,&output->ifUnmodifiedSince))
             { output->ifUnmodifiedSinceSet=1; return 1; }
            return 0;
        break;
        //--------------------------------------------------------------
        case HTTPHEADER_EXPECT :
            payload_start+=strlen("EXPECT:");
            {
              unsigned int start=payload_start;
              unsigned int end=request_length;
              while ( (start<end) && ( (request[start]==' ') || (request[start]=='\t') ) ) { ++start; }
              while ( (end>start) && ( (request[end-1]==' ') || (request[end-1]=='\t') ) ) { --end; }
              // cppcheck-suppress knownConditionTrueFalse ; false positive , tests/test_request_framing.py takes this branch
              if ( (end-start==12) && (strncasecmp(request+start,"100-continue",12)==0) )
               { output->expectContinue=1; }
              else
               { output->expectUnsupported=1; }
            }
            return 1;
        break;
        //--------------------------------------------------------------
        case HTTPHEADER_TRANSFER_ENCODING :
            payload_start+=strlen("TRANSFER-ENCODING:");
            {
              unsigned int i=payload_start;
              unsigned int sawCoding=0;
              while (i<request_length)
               {
                 while ( (i<request_length) && ( (request[i]==' ') || (request[i]=='\t') || (request[i]==',') ) ) { ++i; }
                 unsigned int start=i;
                 while ( (i<request_length) && (request[i]!=',') ) { ++i; }
                 unsigned int end=i;
                 while ( (end>start) && ( (request[end-1]==' ') || (request[end-1]=='\t') ) ) { --end; }
                 if (end>start)
                  {
                    sawCoding=1;
                    if ( (end-start==7) && (strncasecmp(request+start,"chunked",7)==0) )        { output->chunked=1; } else
                    if ( (end-start==8) && (strncasecmp(request+start,"identity",8)==0) )      { /*No-op*/ } else
                                                                                               { output->transferEncodingUnsupported=1; }
                  }
               }
              if (!sawCoding) { output->transferEncodingUnsupported=1; } //An empty TE header is malformed
            }
            return 1;
        break;
        //--------------------------------------------------------------
        case HTTPHEADER_RANGE :
             payload_start+=strlen("RANGE:");
             if (!ParseRangeHTTPLine(output,request+payload_start,request_length-payload_start))
             {
               //Invalid/unsupported range : ignore it and serve the full representation
               output->rangeRequested=0;
               output->rangeKind=HTTP_RANGE_NONE;
               output->range_start=0;
               output->range_end=0;
               return 0;
             }
             return 1;
        break;
        //--------------------------------------------------------------
        case HTTPHEADER_REFERRER : //The same case as HTTPHEADER_REFERER
             payload_start+=strlen("REFERRER:");
             output->referer=request+payload_start;
             output->refererLength=request_length-payload_start;
        break;
        case HTTPHEADER_REFERER :
             payload_start+=strlen("REFERER:");
             output->referer=request+payload_start;
             output->refererLength=request_length-payload_start;
             return 1;
        break;
        //--------------------------------------------------------------
     };

     //If we are a POST request also consider POST possibilities , implemented in post_header_analysis.c
     if ( (MASTER_ENABLE_POST) && (output->requestType==POST) )
     {
        return AnalyzePOSTLineRequest(instance,output,request,request_length,lines_gathered );
     }

     //FIX (request smuggling / desync) : Content-Length used to be ignored for every method except POST , so the body
     //of e.g. "GET / HTTP/1.1 + Content-Length: 40" was parsed as the next request on a keep-alive connection.
     //Record it for every other method too ( and reject invalid/duplicate values like for POST ) ,
     //ValidateParsedRequest() then closes the connection after answering instead of reading the body as a request.
     if ( (output->requestType!=POST) && (request_length>=15) && (strncasecmp(request,"CONTENT-LENGTH:",15)==0) )
     {
        return ParseContentLengthHeaderValue(output,request+15,request_length-15);
     }


   }

  return 0;
}


