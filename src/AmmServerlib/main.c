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
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <limits.h>
// --------------------------------------------
#include "version.h"
// --------------------------------------------
#include "AmmServerlib.h"
#include "server_configuration.h"
#include "AString/AString.h"
// --------------------------------------------
#include "threads/serverAbstraction.h"
#include "network/openssl_server.h"
#include "network/file_server.h"
#include "security/banlist.h"
// --------------------------------------------
#include "cache/file_caching.h"
#include "cache/dynamic_requests.h"
#include "cache/client_list.h"
#include "cache/session_list.h"
// --------------------------------------------
#include "scheduler/scheduler.h"
// --------------------------------------------
#include "tools/serverMonitor.h"
#include "tools/http_tools.h"
#include "tools/logs.h"
#include "tools/time_provider.h"
// --------------------------------------------
#include "header_analysis/get_data.h"
#include "header_analysis/post_data.h"
#include "header_analysis/cookie_data.h"
// --------------------------------------------
#include "templates/editor.h"
#include "templates/login.h"
// --------------------------------------------

//This is for calling back a client function after receiving
//a sigkill or other signal , after using AmmServer_RegisterTerminationSignal

char * AmmServer_Version()
{
  return (char*) FULLVERSION_STRING;
}

int AmmServer_CheckIfHeaderBinaryAreTheSame(int headerSpec)
{
  if (AMMAR_SERVER_HTTP_HEADER_SPEC != headerSpec)
    {
      fprintf(stderr,RED "Please note that an inconsistency of binary and its header has been detected\n" NORMAL);
      return 0;
    }
  return 1;
}

int AmmServer_GetDateString(char * output , unsigned int maxOutput)
{
  return GetDateString(output,maxOutput,0,1,0,0,0,0,0,0,0);
}

int AmmServer_AppendToFile(const char * filename,const char * msg)
{
  return FileAppend(filename,msg);
}


void AmmServer_GeneralPrintFromBuffer( char * buffer, char * color,char * label,const char *format , va_list * arglist)
{
  // unsigned int formatLength = 64+strlen(label)+strlen(format);
   //char * coloredFormat= (char *) malloc( sizeof(char) * (formatLength+1) );
   //memset(coloredFormat,0,sizeof(char)* (formatLength+1));

   if (buffer!=0)
   {
     buffer[0]=0;
     strcpy(buffer,color);
     strcat(buffer,label);
     strcat(buffer,": ");
     strcat(buffer,format);
     strcat(buffer," \n ");
     strcat(buffer,NORMAL );

     vfprintf(stderr,buffer, *arglist );
     fflush(stderr);
   } else
   {
      fprintf(stderr,RED "AmmServer_GeneralPrintFromBuffer failed to output %s, not enough memory..\n",format);
   }
 return;
}


void AmmServer_GeneralPrint( char * color,char * label,const char *format , va_list * arglist)
{
   if (color==0)  {return ; }
   if (label==0)  {return ; }
   if (format==0) {return ; }

   char stackBuffer[4097]={0};
   unsigned int formatLength = 64+strlen(label)+strlen(format);

   if (formatLength>4096)
   {
     char * coloredFormat= (char *) malloc( sizeof(char) * (formatLength+1) );

      if (coloredFormat!=0)
       {
         memset(coloredFormat,0,sizeof(char)* (formatLength+1));
         AmmServer_GeneralPrintFromBuffer(coloredFormat,color,label,format,arglist);
         free(coloredFormat);
       } else
       { fprintf(stderr,RED "AmmServer_GeneralPrint failed to output %s, not enough memory..\n",format); }
   }
     else
   {
     AmmServer_GeneralPrintFromBuffer(stackBuffer,color,label,format,arglist);
   }


 return;
}

void AmmServer_Warning( const char *format , ... )  { va_list arglist; va_start( arglist, format ); AmmServer_GeneralPrint(YELLOW,"Warning",format, &arglist );      va_end( arglist ); }
void AmmServer_Error( const char *format , ... )    { va_list arglist; va_start( arglist, format ); AmmServer_GeneralPrint(RED,"Error",format, &arglist );           va_end( arglist ); }
void AmmServer_Success( const char *format , ... )  { va_list arglist; va_start( arglist, format ); AmmServer_GeneralPrint(GREEN,"Success",format, &arglist );       va_end( arglist ); }
void AmmServer_Info( const char *format , ... )     { va_list arglist; va_start( arglist, format ); AmmServer_GeneralPrint(WHITE,"Info",format, &arglist );          va_end( arglist ); }
void AmmServer_Stub( const char *format , ... )     { va_list arglist; va_start( arglist, format ); AmmServer_GeneralPrint(RED,"Not Implemented",format, &arglist ); va_end( arglist ); }

int AmmServer_Stop(struct AmmServer_Instance * instance)
{
  warningID(ASV_WARNING_STOP_INITIATED);
  if (!instance) { return 0; }

  if ( instance->webserverMonitorEnabled )
  {
    AmmServer_RemoveResourceHandler(instance,&instance->webserverMonitorPage,1);
  }

  ASRV_StopHTTPServer(instance);

  //FIX (use-after-free on shutdown) : detached client threads that outlived the shutdown wait ( see
  //StopThreadedHTTPServer ) still use the cache , the session list , the thread pool and the instance itself.
  //Freeing them here used to make those threads touch freed memory , leaking them instead is harmless at shutdown.
  if (AmmServer_StopLeftClientThreadsRunning(instance))
  {
    AmmServer_Error("Client threads are still running , not freeing the server instance\n");
    CloseAccessAndErrorLogs();
    warningID(ASV_WARNING_STOP_COMPLETED);
    return 0;
  }

  cache_Destroy(instance);
  sessionList_close(instance->sessionList);

  if (instance->threads_pool!=0)    { free(instance->threads_pool); instance->threads_pool=0; }
  if (instance->prespawned_pool!=0) { free(instance->prespawned_pool); instance->prespawned_pool=0; }
  if (instance!=0)                  { free(instance); }

  CloseAccessAndErrorLogs(); //See LOG_LINE_BUFFERED (server_configuration.h) - guarantees buffered log data isn't lost here

  warningID(ASV_WARNING_STOP_COMPLETED);
  return 1;
}

//Without TZ set, glibc re-stats /etc/localtime on every single localtime() call ( every dynamic-content callback
//that timestamps its output pays this ) to detect timezone changes without a restart. Pointing TZ at the file
//directly makes glibc cache its parsed rules once and never touch the filesystem again - this is process-global
//state, so every thread's localtime() calls benefit for free with no per-thread work or locking needed.
static void CacheTimezoneData()
{
  if (getenv("TZ")==0) { setenv("TZ",":/etc/localtime",1); }
  tzset();
}

struct AmmServer_Instance * AmmServer_StartSSL( const char * name ,
                                               const char * ip,
                                               unsigned int port,
                                               const char * conf_file,
                                               const char * web_root_path,
                                               const char * templates_root_path,
                                               const char * ssl_cert,
                                               const char * ssl_key
                                              )
{
  fprintf(stderr,"Binding AmmarServer v%s to %s:%u\n",FULLVERSION_STRING,ip,port);
  printDisclaimer();
  CacheTimezoneData();

  snprintf(AccessLog,MAX_FILE_PATH,"log/%s_access.log",name);
  snprintf(ErrorLog,MAX_FILE_PATH,"log/%s_error.log",name);
  fprintf(stderr,"Access logged @ %s , Errors logged @ %s \n ",AccessLog,ErrorLog);

  struct AmmServer_Instance * instance = (struct AmmServer_Instance *) malloc(sizeof(struct AmmServer_Instance));
  if (!instance) { fprintf(stderr,"AmmServer_StartSSL failed to allocate instance\n"); return 0; }
  memset(instance,0,sizeof(struct AmmServer_Instance));

  instance->sslserversock          = -1;
  instance->serversock             = -1; //FIX : 0 is stdin , StopThreadedHTTPServer() must not shutdown() it if no socket was ever made
  instance->accept_epoll_fd        = -1;
  instance->apiNotifyFd            = -1;
  instance->settings.HTTPS_PORT    = 443;
  #if USE_OPENSSL
  signal(SIGPIPE, SIG_IGN);
  #endif

  instance->threads_pool = (pthread_t *) malloc(sizeof(pthread_t) * MAX_CLIENT_THREADS);
  if (!instance->threads_pool) { fprintf(stderr,"AmmServer_StartSSL failed to allocate thread pool\n"); free(instance); return 0; }
  memset(instance->threads_pool,0,sizeof(pthread_t)*MAX_CLIENT_THREADS);

  snprintf(instance->instanceName,MAX_INSTANCE_NAME_STRING,"%s",name);
  instance->settings.MAX_POST_TRANSACTION_SIZE = DEFAULT_MAX_HTTP_POST_REQUEST_HEADER;

  LoadConfigurationFile(instance,conf_file);
  if (port!=0) { instance->settings.BINDING_PORT = port; }
  EmmitPossibleConfigurationWarnings(instance);

  /* Apply SSL cert/key BEFORE spawning the server thread so that
     StartThreadedHTTPServer can bind port 443 while still root. */
  #if USE_OPENSSL
  if (ssl_cert && ssl_key && ssl_cert[0]!=0 && ssl_key[0]!=0)
  {
    AssignStr(&instance->settings.SSL_CERT_PATH, ssl_cert);
    AssignStr(&instance->settings.SSL_KEY_PATH,  ssl_key);
    instance->settings.ENABLE_HTTPS = 1;
    fprintf(stderr,"SSL: initializing context (cert=%s key=%s) uid=%u\n", ssl_cert, ssl_key, getuid());
    if (!ASRV_SSL_InitContext(instance))
    {
      fprintf(stderr,"SSL: InitContext FAILED — HTTPS disabled\n");
    } else {
      fprintf(stderr,"SSL: context ready, will bind HTTPS port %d in server thread\n", instance->settings.HTTPS_PORT);
    }
  }
  #endif // USE_OPENSSL

  cache_Initialize(instance, MAX_SEPERATE_CACHE_ITEMS, MAX_CACHE_SIZE_IN_MB, MAX_CACHE_SIZE_FOR_EACH_FILE_IN_MB);
  instance->sessionList = sessionList_initialize(name);

  if (ASRV_StartHTTPServer(instance,ip,instance->settings.BINDING_PORT,web_root_path,templates_root_path))
  {
    AccessLogAppend("127.0.0.1",0,"startup",1,0,"startup","ammarserver");
    return instance;
  } else {
    AmmServer_Stop(instance);
    return 0;
  }
}

//The body of AmmServer_Start , plus the things an API-mode instance has to have set *before* the server
//thread exists : the accept loop consults instance->apiHandler on every accept , so a handler installed only
//after AmmServer_Start had returned would leave a window where the first connections to arrive got dispatched
//into the file-serving pipeline instead , and SO_REUSEPORT only counts if it is on the socket before the server
//thread binds it. AmmServer_Start passes 0 for all of them and behaves exactly as it always has.
static struct AmmServer_Instance * StartInstance( const char * name ,
                                                  const char * ip,
                                                  unsigned int port,
                                                  const char * conf_file,
                                                  const char * web_root_path,
                                                  const char * templates_root_path,
                                                  void * apiHandler,
                                                  unsigned int apiMaxResponseSize,
                                                  unsigned int apiRingCount,
                                                  unsigned char reusePort
                                                )
{
  fprintf(stderr,"Binding AmmarServer v%s to %s:%u\n",FULLVERSION_STRING,ip,port);

  printDisclaimer();
  CacheTimezoneData();

  //log/ could be a global directory
  snprintf(AccessLog,MAX_FILE_PATH,"log/%s_access.log",name);
  snprintf(ErrorLog,MAX_FILE_PATH,"log/%s_error.log",name);
  fprintf(stderr,"Access logged @ %s , Errors logged @ %s \n ",AccessLog,ErrorLog);

  //Allocate and Clear instance..
  struct AmmServer_Instance * instance = (struct AmmServer_Instance *) malloc(sizeof(struct AmmServer_Instance));
  if (!instance) { fprintf(stderr,"AmmServer_Start failed to allocate a new instance \n"); return 0; }
  memset(instance,0,sizeof(struct AmmServer_Instance));

  instance->sslserversock          = -1;
  instance->serversock             = -1; //FIX : 0 is stdin , StopThreadedHTTPServer() must not shutdown() it if no socket was ever made
  instance->accept_epoll_fd        = -1;
  instance->apiNotifyFd            = -1;
  instance->settings.HTTPS_PORT    = 443;
  instance->apiHandler             = apiHandler;
  instance->apiMaxResponseSize     = apiMaxResponseSize;
  instance->apiRingCount           = (unsigned char) ( (apiRingCount>255) ? 255 : apiRingCount );
  instance->reusePort              = reusePort;

  #if USE_OPENSSL
  signal(SIGPIPE, SIG_IGN); /* SSL_write can trigger SIGPIPE on broken connections */
  #endif // USE_OPENSSL
  //fprintf(stderr,"Initial AmmServer_Start instance pointing @ %p \n",instance);//Clear instance..!

  instance->threads_pool = (pthread_t *) malloc( sizeof(pthread_t) * MAX_CLIENT_THREADS);
  if (!instance->threads_pool) { fprintf(stderr,"AmmServer_Start failed to allocate %d records for a thread pool\n",MAX_CLIENT_THREADS); free(instance); return 0; }
  memset(instance->threads_pool,0,sizeof(pthread_t)*MAX_CLIENT_THREADS);


  snprintf(instance->instanceName,MAX_INSTANCE_NAME_STRING,"%s",name); // TODO: check for MAX_INSTANCE_NAME_STRING



  //fprintf(stderr,"Initial AmmServer_Start ( name %s ) thread pool pointing @ %p \n",instance->instanceName,instance->threads_pool);//Clear instance..!



   instance->settings.MAX_POST_TRANSACTION_SIZE = DEFAULT_MAX_HTTP_POST_REQUEST_HEADER;


  //LoadConfigurationFile happens before dropping root id so we are more sure that we will manage to read the configuration file..
  LoadConfigurationFile(instance,conf_file);

  //LoadConfigurationFile may set a binding port but if the parent call set a nonzero a port setting here it overrides configuration file....
  if (port!=0) { instance->settings.BINDING_PORT = port; }

  //This line explains configuration conflicts in a user understandable manner :p
  EmmitPossibleConfigurationWarnings(instance);

  //Initialize SSL context if cert+key were provided via config file
  #if USE_OPENSSL
  if ( instance->settings.ENABLE_HTTPS &&
       instance->settings.SSL_CERT_PATH &&
       instance->settings.SSL_KEY_PATH  )
  {
    ASRV_SSL_InitContext(instance);
    /* HTTPS socket is bound inside StartThreadedHTTPServer while root is still held */
  }
  #endif // USE_OPENSSL

  cache_Initialize( instance,
                   /*These are the file cache settings , file caching is the mechanism that holds dynamic content and
                     speeds up file serving by not accessing the whole disk drive subsystem ..*/
                   MAX_SEPERATE_CACHE_ITEMS , /*Seperate items*/
                   MAX_CACHE_SIZE_IN_MB   , /*MB Limit for the WHOLE Cache*/
                   MAX_CACHE_SIZE_FOR_EACH_FILE_IN_MB    /*MB Max Size of Individual File*/
                  );
  instance->sessionList = sessionList_initialize(name);

   if (ASRV_StartHTTPServer(instance,ip,instance->settings.BINDING_PORT,web_root_path,templates_root_path))
      {
          //All is well , we return a valid instance
            AccessLogAppend("127.0.0.1",0,"startup",1,0,"startup","ammarserver");
          return instance;
      } else
      {
          AmmServer_Stop(instance);
          return 0;
      }

  return 0;
}

struct AmmServer_Instance * AmmServer_Start( const char * name ,
                                             const char * ip,
                                             unsigned int port,
                                             const char * conf_file,
                                             const char * web_root_path,
                                             const char * templates_root_path
                                            )
{
  return StartInstance(name,ip,port,conf_file,web_root_path,templates_root_path,0,0,0,0);
}

struct AmmServer_Instance * AmmServer_StartAPI( const char * name ,
                                                const char * ip,
                                                unsigned int port,
                                                const char * conf_file,
                                                void * callback,
                                                unsigned int maxResponseSize
                                               )
{
  if (callback==0) { AmmServer_Error("AmmServer_StartAPI called without a callback , there would be nothing to serve"); return 0; }

  //API mode serves no files , so the web root and the template root are never consulted ; the current
  //directory keeps the cache's own path handling happy without implying a public_html/ that need not exist.
  return StartInstance(name,ip,port,conf_file,"./","./",callback,maxResponseSize,0,0);
}

struct AmmServer_Instance * AmmServer_StartAPIOnRings( const char * name ,
                                                       const char * ip,
                                                       unsigned int port,
                                                       const char * conf_file,
                                                       void * callback,
                                                       unsigned int maxResponseSize,
                                                       unsigned int rings
                                                      )
{
  if (callback==0) { AmmServer_Error("AmmServer_StartAPIOnRings called without a callback , there would be nothing to serve"); return 0; }
  if (rings==0) { rings=1; }

  return StartInstance(name,ip,port,conf_file,"./","./",callback,maxResponseSize,rings,0);
}

struct AmmServer_Instance * AmmServer_StartAPIOnRingsReusingPort( const char * name ,
                                                                  const char * ip,
                                                                  unsigned int port,
                                                                  const char * conf_file,
                                                                  void * callback,
                                                                  unsigned int maxResponseSize,
                                                                  unsigned int rings
                                                                 )
{
  if (callback==0) { AmmServer_Error("AmmServer_StartAPIOnRingsReusingPort called without a callback , there would be nothing to serve"); return 0; }
  if (rings==0) { rings=1; }

  return StartInstance(name,ip,port,conf_file,"./","./",callback,maxResponseSize,rings,1);
}

struct AmmServer_Instance * AmmServer_StartWithArgs(const char * name ,
                                                    int argc,
                                                    char ** argv ,
                                                    const char * ip,
                                                    unsigned int port,
                                                    const char * conf_file,
                                                    const char * web_root_path,
                                                    const char * templates_root_path)
{
   //First prepare some buffers with default values for all the arguments
   char serverName[MAX_FILE_PATH]="default";
   char webserver_root[MAX_FILE_PATH]="public_html/";
   char templates_root[MAX_FILE_PATH]="public_html/templates/";
   char configuration_file[MAX_FILE_PATH]={0};
   char bindIP[MAX_IP_STRING_SIZE]="0.0.0.0";
   unsigned int bindPort=8080;
   char sslCert[MAX_FILE_PATH]={0};
   char sslKey[MAX_FILE_PATH]={0};

   //If we have arguments we change our buffers
   if (name!=0)              {  snprintf(serverName,MAX_FILE_PATH,"%s",name); }
   if (web_root_path!=0)     {  snprintf(webserver_root,MAX_FILE_PATH,"%s",web_root_path); }
   if (templates_root_path!=0) {  snprintf(templates_root,MAX_FILE_PATH,"%s",templates_root_path); }
   if (conf_file!=0)         {  snprintf(configuration_file,MAX_FILE_PATH,"%s",conf_file); }
   if (ip!=0)                {  snprintf(bindIP,MAX_IP_STRING_SIZE,"%s",ip); }
   if (port!=0)              {  bindPort=port; }

   //If we have a command line arguments we overwrite our buffers
  unsigned int argcUI = argc;
  if ( (argcUI>0) && (argv!=0) )
  {
   unsigned int i=0;
   for (i=0; i<argcUI; i++)
   {
    if ((strcmp(argv[i],"-prefork")==0)&&(argcUI>i+1))     { MAX_CLIENT_PRESPAWNED_THREADS = atoi(argv[i+1]);     fprintf(stderr,"Prespawned threads set to %u \n",MAX_CLIENT_PRESPAWNED_THREADS); } else
    if ((strcmp(argv[i],"-bind")==0)&&(argcUI>i+1))        { snprintf(bindIP,MAX_IP_STRING_SIZE,"%s",argv[i+1]);        fprintf(stderr,"Binding to %s \n",bindIP); } else
    if ((strcmp(argv[i],"-p")==0)&&(argcUI>i+1))           { bindPort = atoi(argv[i+1]);                          fprintf(stderr,"Binding to Port %u \n",bindPort); } else
    if ((strcmp(argv[i],"-port")==0)&&(argcUI>i+1))        { bindPort = atoi(argv[i+1]);                          fprintf(stderr,"Binding to Port %u \n",bindPort); } else
    if ((strcmp(argv[i],"-rootdir")==0)&&(argcUI>i+1))     { snprintf(webserver_root,MAX_FILE_PATH,"%s",argv[i+1]);     fprintf(stderr,"Setting web server root directory to %s \n",webserver_root); } else
    if ((strcmp(argv[i],"-templatedir")==0)&&(argcUI>i+1)) { snprintf(templates_root,MAX_FILE_PATH,"%s",argv[i+1]);     fprintf(stderr,"Setting web template directory to %s \n",templates_root); } else
    if ((strcmp(argv[i],"-conf")==0)&&(argcUI>i+1))        { snprintf(configuration_file,MAX_FILE_PATH,"%s",argv[i+1]); fprintf(stderr,"Reading Configuration file %s \n",configuration_file); } else
    if ((strcmp(argv[i],"-sslcert")==0)&&(argcUI>i+1))     { snprintf(sslCert,MAX_FILE_PATH,"%s",argv[i+1]);            fprintf(stderr,"SSL certificate set to %s \n",sslCert); } else
    if ((strcmp(argv[i],"-sslkey")==0)&&(argcUI>i+1))      { snprintf(sslKey,MAX_FILE_PATH,"%s",argv[i+1]);             fprintf(stderr,"SSL private key set to %s \n",sslKey); } else
    if ((strcmp(argv[i],"--neverban")==0)&&(argcUI>i+1))   { if (banlist_neverBan(argv[i+1])) { fprintf(stderr,"Will never ban %s \n",argv[i+1]); } else { AmmServer_Error("--neverban %s ignored , not an IP address or too many of them\n",argv[i+1]); } } else
    if (strcmp(argv[i],"--nobanlist")==0)                  { banlist_disable(); AmmServer_Warning("--nobanlist : IP bans are DISABLED for this process ( nothing enforced , no strikes , db/autoban untouched ) - for testing only\n"); }
   }
  }

  if (sslCert[0]!=0 && sslKey[0]!=0)
  {
    /* AmmServer_StartSSL initializes the SSL context BEFORE spawning the server
       thread, so StartThreadedHTTPServer can bind the HTTPS port while still root. */
    return AmmServer_StartSSL(name,bindIP,bindPort,configuration_file,webserver_root,templates_root,sslCert,sslKey);
  }

  return AmmServer_Start(name,bindIP,bindPort,configuration_file,webserver_root,templates_root);
}

int AmmServer_Running(struct AmmServer_Instance * instance)
{
  if (GLOBAL_KILL_SERVER_SWITCH) { return 0; } //A termination signal arrived , see AmmServer_GlobalTerminationHandler
  return ASRV_HTTPServerIsRunning(instance);
}

int AmmServer_DynamicRequestReturnFile(struct AmmServer_DynamicRequest  * rqst,const char * filename)
{
  if ( (rqst==0) || (rqst->content==0) || (filename==0) || ( strlen(filename)==0) )  { return 0; }
  rqst->contentContainsPathToFileToBeStreamed=1;
  snprintf(rqst->content,rqst->MAXcontentSize,"%s",filename);
  return 1;
}

int AmmServer_AddTrustedStreamDirectory(const char * directory)
{
  return AddTrustedStreamDirectory(directory);
}

void* AmmServer_DynamicRequestReturnMemoryHandler(struct AmmServer_DynamicRequest  * rqst,struct AmmServer_MemoryHandler * content)
{
  if (content==0) { return 0; }
  if (content->content==0) { return 0; }
  if (content->contentSize==0) { return 0; }

  if (rqst->MAXcontentSize <= content->contentSize )
  {
    AmmServer_Error("Not enough space to serve AmmServer_DynamicRequestReturnMemoryHandler ..");
    return 0;
  }

  memcpy(rqst->content,content->content,content->contentSize);
  rqst->contentSize = content->contentSize;
  rqst->content[rqst->contentSize]=0;//Null termination..

  return 0;
}

//This call , calls  callback every time a request hits the server..
//The outer layer of the server can do interesting things with it :P
//request_type is supposed to be GET , HEAD , POST , CONNECT , etc..
int AmmServer_AddRequestHandler(struct AmmServer_Instance * instance,struct AmmServer_RequestOverride_Context * RequestOverrideContext,const char * request_type,void * callback)
{
  if ( (instance==0)||(RequestOverrideContext==0)||(request_type==0)||(callback==0) ) { return 0; }

  //strncpy() does not terminate when the source is exactly the destination size ,
  //so clear the field first and reserve one byte for the NUL.
  memset(RequestOverrideContext->requestHeader,0,sizeof(RequestOverrideContext->requestHeader));
  strncpy( RequestOverrideContext->requestHeader , request_type , sizeof(RequestOverrideContext->requestHeader)-1 ) ;
  RequestOverrideContext->request=0;

  instance->clientRequestHandlerOverrideContext = RequestOverrideContext;
  RequestOverrideContext->request_override_callback = callback;

  //No per-request state is written to this shared context : callClientRequestHandler()
  //hands the callback a thread-local copy , so serving threads cannot race on it.

  return 1;
}

//Puts the instance in API mode , where one epoll event loop owns every connection and this callback is the
//whole server. See AmmServer_SetAPIHandler's documentation ( AmmServerlib.h ) and epollAPIServer.h .
int AmmServer_SetAPIHandler(struct AmmServer_Instance * instance,void * callback,unsigned int maxResponseSize)
{
  if ( (instance==0) || (callback==0) ) { return 0; }

  instance->apiHandler = callback;
  instance->apiMaxResponseSize = maxResponseSize;

  return 1;
}

int AmmServer_SetAPIBatchHandler(struct AmmServer_Instance * instance,void * batchCallback)
{
  if (instance==0) { return 0; }

  //The ring thread may already be serving , and reads this once per pass ( see uringAPIServer.c ).
  __atomic_store_n(&instance->apiBatchHandler,batchCallback,__ATOMIC_RELEASE);

  return 1;
}

int AmmServer_SetAPIWebSocketHandler(
                                     struct AmmServer_Instance * instance,
                                     const char * path,
                                     void (*callback)(struct AmmServer_Instance * instance,
                                                      const struct AmmServer_APIRequest * rqst,
                                                      int fd,
                                                      const char * leftover,
                                                      unsigned int leftoverLength,
                                                      void * userData),
                                     void * userData
                                    )
{
  if (instance==0) { return 0; }
  //Ring sockets are direct descriptors private to their ring ( see uringAPIServer.c ) , there is no fd to hand over.
  if (instance->apiRingCount>0) { return 0; }

  if (callback==0)
  {
    __atomic_store_n(&instance->apiWebSocketHandler,(void*) 0,__ATOMIC_RELEASE);
    return 1;
  }

  if ( (path==0) || (path[0]!='/') ) { return 0; }
  size_t pathLength = strlen(path);
  if (pathLength>=sizeof(instance->apiWebSocketPath)) { return 0; }

  //The event loop reads the handler with an acquire load and only then the path and user data , so these are
  //published before the handler is. Changing the path of a handler that is already set is not supported.
  if (__atomic_load_n(&instance->apiWebSocketHandler,__ATOMIC_ACQUIRE)!=0) { return 0; }
  memcpy(instance->apiWebSocketPath,path,pathLength+1);
  instance->apiWebSocketUserData = userData;
  __atomic_store_n(&instance->apiWebSocketHandler,(void*) callback,__ATOMIC_RELEASE);

  return 1;
}

int AmmServer_SetAPINotifyFD(struct AmmServer_Instance * instance,int fd,void (*callback)(struct AmmServer_Instance * instance))
{
  if (instance==0) { return 0; }

  //Read by the ring thread once per pass. Set before serving starts ; there is no ordering to arrange here
  //because a write to the fd before the poll is armed simply stays readable until it is.
  instance->apiNotifyCallback = callback;
  __atomic_store_n(&instance->apiNotifyFd,fd,__ATOMIC_RELEASE);

  return 1;
}

int AmmServer_AddScheduler (
                            struct AmmServer_Instance * instance,
                            const char * resource_name ,
                            void * callback,
                            unsigned int delayMilliseconds,
                            unsigned int repetitions
                           )
{
  AmmServer_Stub("TODO add scheduler code ( %s ) .. \n",instance->instanceName);
  return schedulerAdd(
                      resource_name ,
                      callback,
                      delayMilliseconds,
                      repetitions
                     );
}

int AmmServer_AddResourceHandler
     ( struct AmmServer_Instance * instance,
       struct AmmServer_RH_Context * context,
       const char * resource_name ,
       //const char * web_root,
       unsigned int allocate_mem_bytes,
       unsigned int callback_every_x_msec,
       void * callback,
       unsigned int scenario
    )
{
   if ( context->requestContext.content!=0 )
    {
      AmmServer_Warning("Context in AmmServer_AddResourceHandler for %s appears to have an already initialized memory part\n",resource_name);
      AmmServer_Warning("Make sure that you are using a seperate context for each AmmServer_AddResourceHandler call you make..\n");
    }
   memset(context,0,sizeof(struct AmmServer_RH_Context));
   snprintf(context->resource_name,MAX_RESOURCE,"%s",resource_name);

   //Each New Resource Handler inherits the central webserver root, if we really know what we are doing  we can set up a different root dir per context
   //But this is almost never needed..
   snprintf(context->web_root_path,MAX_FILE_PATH,"%s",instance->webserver_root);
   context->requestContext.instance=instance; // Remember the instance that created this..
   context->requestContext.MAXcontentSize=allocate_mem_bytes;
   context->callback_every_x_msec=callback_every_x_msec;
   context->last_callback=0; //This is important because a random value here will screw up things with callback_every_x_msec..
   context->callback_cooldown=0;
   context->RH_Scenario = scenario;

   if((scenario&ENABLE_RECEIVING_FILES)        == ENABLE_RECEIVING_FILES         ) { context->enablePOST=1; instance->settings.ENABLE_POST=1; } else { context->enablePOST=0; }
   if((scenario&DIFFERENT_PAGE_FOR_EACH_CLIENT)== DIFFERENT_PAGE_FOR_EACH_CLIENT ) { context->needsDifferentPageForEachClient=1;              } else { context->needsDifferentPageForEachClient=0; }
   if((scenario&SAME_PAGE_FOR_ALL_CLIENTS)     == SAME_PAGE_FOR_ALL_CLIENTS      ) { context->needsSamePageForAllClients=1;                   } else { context->needsSamePageForAllClients=0; }

   if ( allocate_mem_bytes>0 )
    {
       context->requestContext.content = (char*) malloc( sizeof(char) * allocate_mem_bytes );
       if (context->requestContext.content==0) { AmmServer_Warning("Could not allocate space for request Context"); }
    }

   context->dynamicRequestCallbackFunction=callback;
   if (callback==0) { AmmServer_Warning("No callback passed for a new AmmServer_AddResourceHandler "); }


   int returnValue = cache_AddMemoryBlock(instance,context);

   if (!returnValue)
   {
     AmmServer_Error("Failed adding new resource handler\n Resource name `%s` will be unavailable\n",resource_name);
   }

  return returnValue;
}

/**
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
                                  Built-in and ready to use Dynamic Request Functionality calls..
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
**/

void * AmmServer_EditorCallback(struct AmmServer_DynamicRequest  * rqst)
{
  return editor_callback(rqst);
}

void * AmmServer_LoginCallback(struct AmmServer_DynamicRequest  * rqst)
{
  return login_callback(rqst);
}

int AmmServer_AddEditorResourceHandler(
                                       struct AmmServer_Instance * instance,
                                       struct AmmServer_RH_Context * context,
                                       const char * resource_name ,
                                       //const char * web_root ,
                                       void * callback
                                      )
{
 #warning "TODO: Also remove editor resource handler"
 int res = AmmServer_AddResourceHandler (  instance, context, resource_name , 16000, 0, callback, DIFFERENT_PAGE_FOR_EACH_CLIENT|ENABLE_RECEIVING_FILES );

  if (res) { AmmServer_DoNOTCacheResourceHandler(instance,context); }
 return res;
}

int AmmServer_EnableMonitor( struct AmmServer_Instance * instance)
{
  warningID(ASV_WARNING_ENABLING_MONITOR);
  instance->webserverMonitorEnabled=1;
  return AmmServer_AddResourceHandler
     ( instance,
       &instance->webserverMonitorPage,
       "/monitor.html",
       16000,
       10,
       &serveMonitorPage,
       SAME_PAGE_FOR_ALL_CLIENTS
    );

}

/**
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
**/
int AmmServer_PreCacheFile(struct AmmServer_Instance * instance,const char * filename)
{
  unsigned int index=0;
  return cache_AddFile(instance,filename,&index,0);
}

int AmmServer_DoNOTCacheResourceHandler(struct AmmServer_Instance * instance,struct AmmServer_RH_Context * context)
{
    //gcc for some weird reason complains
    char resource_name[MAX_FILE_PATH+MAX_RESOURCE+1]={0};

    snprintf(resource_name,MAX_FILE_PATH+MAX_RESOURCE,"%s%s",context->web_root_path,context->resource_name);
    ReducePathSlashes_Inplace(resource_name);

    return cache_AddDoNOTCacheRuleForResource(instance,resource_name);
}

int AmmServer_DoNOTCacheResource(struct AmmServer_Instance * instance,const char * resource_name)
{
    return cache_AddDoNOTCacheRuleForResource(instance,resource_name);
}

int AmmServer_SetResourceHandlerContentType(struct AmmServer_Instance * instance,struct AmmServer_RH_Context * context,const char * contentType)
{
    if ( (instance==0) || (context==0) || (contentType==0) ) { return 0; }

    //It goes into the response header verbatim , so one printable line that fits , or nothing
    unsigned int length=strlen(contentType);
    if ( (length==0) || (length>MAX_CONTENT_TYPE) ) { return 0; }
    for (unsigned int i=0; i<length; i++)
      { if ( ((unsigned char) contentType[i]<0x20) || ((unsigned char) contentType[i]==0x7F) ) { return 0; } }

    char resource_name[MAX_FILE_PATH+MAX_RESOURCE+1]={0};
    snprintf(resource_name,MAX_FILE_PATH+MAX_RESOURCE,"%s%s",context->web_root_path,context->resource_name);
    ReducePathSlashes_Inplace(resource_name);

    return cache_SetContentTypeForResource(instance,resource_name,contentType);
}

int AmmServer_RemoveResourceHandler(struct AmmServer_Instance * instance,struct AmmServer_RH_Context * context,unsigned char free_mem)
{
  return cache_RemoveContextAndResource(instance,context,free_mem);
}

int AmmServer_GetInfo(struct AmmServer_Instance * instance,unsigned int info_type)
{
  switch (info_type)
   {
     case AMMINF_ACTIVE_CLIENTS : return instance->CLIENT_THREADS_STARTED - instance->CLIENT_THREADS_STOPPED; break;
   };
  return 0;
}
/**
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
               POST / GET / FILE Accessors , this is one of the most basic and crucial functionality of AmmarServer..
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
**/

/// --------------------------------------------------------- POST ---------------------------------------------------------
int _POSTnum(struct AmmServer_DynamicRequest * rqst)
{
 return getNumberOfPOSTItems(rqst);
}

char * _POST(struct AmmServer_DynamicRequest * rqst,const char * name,unsigned int * valueLength)
{
 return  getPointerToPOSTItemValue(rqst,name,valueLength);
}

unsigned int _POSTuint(struct AmmServer_DynamicRequest * rqst,const char * name)
{
  unsigned int valueLength=0;
  const char * value = _POST(rqst,name,&valueLength);
  if (value!=0)
   { return  atoi(value); }
  return 0;
}

int _POSTexists(struct AmmServer_DynamicRequest * rqst,const char * name)
{
  unsigned int valueLength=0;
  return (_POST(rqst,name,&valueLength) != 0 );
}

int _POSTcmp(struct AmmServer_DynamicRequest * rqst,const char * name,const char * what2CompareTo)
{
  unsigned int valueLength=0;
  const char * value = _POST(rqst,name,&valueLength);
  if ( (value==0) || (valueLength==0) ) { return -1; }
  if (what2CompareTo==0)                { return 1; }
  return strcmp(value,what2CompareTo);
}

int _POSTcpy(struct AmmServer_DynamicRequest * rqst,const char * name,char * destination,unsigned int destinationSize)
{
  unsigned int valueLength=0;
  const char * value = _POST(rqst,name,&valueLength);
  return _GENERIC_cpy(value,valueLength,destination,destinationSize);
}
/// -----------------------------------------------------------------------------------------------------------------------

/// --------------------------------------------------------- GET ---------------------------------------------------------
int _GETnum(struct AmmServer_DynamicRequest * rqst)
{
 //return getNumberOfPOSTItems(rqst); ?
 return getNumberOfGETItems(rqst);
}

char * _GET(struct AmmServer_DynamicRequest * rqst,const char * name,unsigned int * valueLength)
{
 return  getPointerToGETItemValue(rqst,name,valueLength);
}

unsigned int _GETuint(struct AmmServer_DynamicRequest * rqst,const char * name)
{
  unsigned int valueLength = 0;
  const char * value = _GET(rqst,name,&valueLength);
  if (value!=0)
   { return atoi(value); }
  return 0;
}

int _GETexists(struct AmmServer_DynamicRequest * rqst,const char * name)
{
  unsigned int valueLength=0;
  return (_GET(rqst,name,&valueLength) != 0 );
}

int _GETcmp(struct AmmServer_DynamicRequest * rqst,const char * name,const char * what2CompareTo)
{
  //fprintf(stderr,"_GETcmp ");
  unsigned int valueLength=0;
  const char * value = _GET(rqst,name,&valueLength);
  if ( (value==0) || (valueLength==0) ) { return -1; }
  if (what2CompareTo==0)                { return 1; }

  //fprintf(stderr,"-> %s vs %s",value,what2CompareTo);
  int result = strcmp(value,what2CompareTo);
  //fprintf(stderr," = %d ",result);

  return result;
}

int _GETcpy(struct AmmServer_DynamicRequest * rqst,const char * name,char * destination,unsigned int destinationSize)
{
  unsigned int valueLength=0;
  const char * value = _GET(rqst,name,&valueLength);
  return _GENERIC_cpy(value,valueLength,destination,destinationSize);
}
/// -----------------------------------------------------------------------------------------------------------------------

/// --------------------------------------------------------- FILES ---------------------------------------------------------
const char * _FILES(struct AmmServer_DynamicRequest * rqst,const char * POSTName,enum TypesOfRequestFields POSTType,unsigned int * outputSize)
{
  switch (POSTType)
  {
    case NAME :       return POSTName; /*This makes no sense*/                        break;
    case VALUE :      return getPointerToPOSTItemValue(rqst,POSTName,outputSize);     break;
    case FILENAME :   return getPointerToPOSTItemFilename(rqst,POSTName,outputSize);  break;
    case TEMPNAME :                                                                   break;
    case TYPE :       return getPointerToPOSTItemType(rqst,POSTName,outputSize);      break;
    case SIZE :                                                                       break;

    default :
      warningID(ASV_WARNING_WRONG_ARGUMENT);
    break;
  };
 return 0;
}
/// -----------------------------------------------------------------------------------------------------------------------

/// --------------------------------------------------------- COOKIE ---------------------------------------------------------
int _COOKIEnum(struct AmmServer_DynamicRequest * rqst)
{
 return getNumberOfCOOKIEItems(rqst);
}

const char * _COOKIE(struct AmmServer_DynamicRequest * rqst,const char * name,unsigned int * valueLength)
{
   return getPointerToCOOKIEItemValue(rqst,name,valueLength);
}

unsigned int _COOKIEuint(struct AmmServer_DynamicRequest * rqst,const char * name)
{
  unsigned int valueLength = 0;
  const char * value = _COOKIE(rqst,name,&valueLength);
  if (value!=0)
   { return atoi(value); }
  return 0;
}

int _COOKIEexists(struct AmmServer_DynamicRequest * rqst,const char * name)
{
  unsigned int valueLength=0;
  return (_COOKIE(rqst,name,&valueLength) != 0 );
}

int _COOKIEcmp(struct AmmServer_DynamicRequest * rqst,const char * name,const char * what2CompareTo)
{
  unsigned int valueLength=0;
  const char * value = _COOKIE(rqst,name,&valueLength);
  if ( (value==0) || (valueLength==0) ) { return -1; }
  if (what2CompareTo==0)                { return 1; }

  //Bounded on purpose , not strcmp() : the last cookie on a header line is never NUL-terminated in
  //place ( see the comment on finalizeGenericCookieField() ) , so `value` can't be trusted as a plain
  //C string here.
  unsigned int compareLength = strlen(what2CompareTo);
  if (compareLength != valueLength) { return (valueLength<compareLength) ? -1 : 1; }
  return memcmp(value,what2CompareTo,valueLength);
}

int _COOKIEcpy(struct AmmServer_DynamicRequest * rqst,const char * name,char * destination,unsigned int destinationSize)
{
  unsigned int valueLength=0;
  const char * value = _COOKIE(rqst,name,&valueLength);
  if ( (value==0) || (destination==0) )    { return 0; }
  if (valueLength+1>destinationSize)        { return 0; }

  //Bounded copy on purpose , not _GENERIC_cpy()/"%s" : same reason as _COOKIEcmp() above , `value` isn't
  //guaranteed to be NUL-terminated for the last cookie on a header line.
  memcpy(destination,value,valueLength);
  destination[valueLength]=0;
  return 1;
}

int AmmServer_SetCookie(struct AmmServer_DynamicRequest * rqst,const char * name,const char * value,int maxAgeSeconds,int httpOnly)
{
  if ( (rqst==0) || (name==0) || (value==0) ) { return 0; }

  //FIX : a value that came from the client ( e.g. a POST field ) could carry a line break and add headers of its own , or
  //a whole second response
  const char * c;
  for (c=name;  *c!=0; c++) { if ( ((unsigned char) *c<0x20) || (*c==0x7F) ) { return 0; } }
  for (c=value; *c!=0; c++) { if ( ((unsigned char) *c<0x20) || (*c==0x7F) ) { return 0; } }

  char newLine[256]={0};
  int written = snprintf(newLine,sizeof(newLine),"Set-Cookie: %s=%s; Path=/;",name,value);
  if ( (written<0) || ((unsigned int)written>=sizeof(newLine)) ) { return 0; } //Wouldn't fit - refuse rather than truncate a cookie value

  //maxAgeSeconds : 0 = a browser-session cookie ( no Max-Age at all ) , >0 = expires after that many seconds ,
  //<0 = expire immediately ( used to clear a cookie, e.g. AmmServer_Logout() )
  if (maxAgeSeconds<0)      { strncat(newLine," Max-Age=0;",sizeof(newLine)-strlen(newLine)-1); }
  else if (maxAgeSeconds>0) { char part[48]={0}; snprintf(part,sizeof(part)," Max-Age=%d;",maxAgeSeconds); strncat(newLine,part,sizeof(newLine)-strlen(newLine)-1); }

  if (httpOnly) { strncat(newLine," HttpOnly;",sizeof(newLine)-strlen(newLine)-1); }
  if ( (rqst->instance!=0) && (rqst->instance->sslAvailable) ) { strncat(newLine," Secure;",sizeof(newLine)-strlen(newLine)-1); }
  strncat(newLine," SameSite=Lax\n",sizeof(newLine)-strlen(newLine)-1);

  unsigned int curLen = strlen(rqst->pendingResponseHeaders);
  if (curLen+strlen(newLine)+1>sizeof(rqst->pendingResponseHeaders)) { return 0; } //Wouldn't fit - refuse rather than truncate/drop a queued header
  strcat(rqst->pendingResponseHeaders,newLine);
  return 1;
}
/// -----------------------------------------------------------------------------------------------------------------------


/// --------------------------------------------------------- SESSION ---------------------------------------------------------
const char * _SESSION(struct AmmServer_DynamicRequest * rqst,const char * name,unsigned int * valueLength)
{
  if (valueLength!=0) { *valueLength=0; }
  if ( (rqst==0) || (rqst->instance==0) ) { return 0; }
  return sessiontList_GetInfo(rqst->instance->sessionList,rqst->sessionToken,name,valueLength);
}

int _SESSIONcpy(struct AmmServer_DynamicRequest * rqst,const char * name,char * destination,unsigned int destinationSize)
{
  unsigned int valueLength=0;
  const char * value = _SESSION(rqst,name,&valueLength);
  if ( (value==0) || (destination==0) )    { return 0; }
  if (valueLength+1>destinationSize)        { return 0; }
  memcpy(destination,value,valueLength);
  destination[valueLength]=0;
  return 1;
}

unsigned int _SESSIONuint(struct AmmServer_DynamicRequest * rqst,const char * name)
{
  unsigned int valueLength = 0;
  const char * value = _SESSION(rqst,name,&valueLength);
  if (value!=0) { return atoi(value); }
  return 0;
}

int _SESSIONexists(struct AmmServer_DynamicRequest * rqst,const char * name)
{
  unsigned int valueLength=0;
  return (_SESSION(rqst,name,&valueLength) != 0 );
}

int _SESSIONset(struct AmmServer_DynamicRequest * rqst,const char * name,const char * value)
{
  if ( (rqst==0) || (rqst->instance==0) || (name==0) || (value==0) ) { return 0; }

  //The first thing stored creates the session , see sessionList_Resume()
  if ( (rqst->sessionToken[0]==0) && (rqst->useSessionLifecycle) )
  {
    unsigned int isNewSession=0;
    if (!getSessionFromHeader(rqst->instance->sessionList,rqst->clientIP,0,0,rqst->sessionToken,sizeof(rqst->sessionToken),&isNewSession)) { return 0; }
    if (!AmmServer_SetCookie(rqst,SESSION_COOKIE_NAME,rqst->sessionToken,0,1))
    { //The client would never learn about it
      sessionList_Destroy(rqst->instance->sessionList,rqst->sessionToken);
      rqst->sessionToken[0]=0;
      return 0;
    }
  }
  return sessiontList_StoreInfo(rqst->instance->sessionList,rqst->sessionToken,name,value);
}

int _SESSIONunset(struct AmmServer_DynamicRequest * rqst,const char * name)
{
  if ( (rqst==0) || (rqst->instance==0) ) { return 0; }
  return sessiontList_UnsetInfo(rqst->instance->sessionList,rqst->sessionToken,name);
}

#define CSRF_SESSION_KEY "_ammserver_csrf"
#define CSRF_TOKEN_RANDOM_BYTES 24

int AmmServer_GenerateCSRFToken(struct AmmServer_DynamicRequest * rqst,char * outToken,unsigned int outTokenSize)
{
  if ( (rqst==0) || (outToken==0) ) { return 0; }

  //Reuse whatever token this session already has, if any - a page reloaded/opened in a second tab shouldn't
  //invalidate a form still open in the first one.
  if ( _SESSIONcpy(rqst,CSRF_SESSION_KEY,outToken,outTokenSize) ) { return 1; }

  char token[64]={0};
  if (!AmmServer_GenerateSecureToken(token,sizeof(token),CSRF_TOKEN_RANDOM_BYTES)) { return 0; }
  if (!_SESSIONset(rqst,CSRF_SESSION_KEY,token))                                   { return 0; }

  snprintf(outToken,outTokenSize,"%s",token);
  return 1;
}

int AmmServer_ValidateCSRFToken(struct AmmServer_DynamicRequest * rqst,const char * submittedToken)
{
  if ( (rqst==0) || (submittedToken==0) || (submittedToken[0]==0) ) { return 0; }

  char expected[64]={0};
  if ( ! _SESSIONcpy(rqst,CSRF_SESSION_KEY,expected,sizeof(expected)) ) { return 0; } //No token was ever issued for this session

  return (strcmp(expected,submittedToken)==0);
}
/// -----------------------------------------------------------------------------------------------------------------------


/**
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
**/

int AmmServer_SignalCountAsBadClientBehaviour(struct AmmServer_DynamicRequest * rqst)
{
   if (rqst==0) { return 0; }
   return banlist_signalBadBehaviour(rqst->clientIP);
}

int AmmServer_SignalMaliciousIP(struct AmmServer_DynamicRequest * rqst)
{
   if (rqst==0) { return 0; }
   return banlist_signalMalicious(rqst->clientIP);
}

int AmmServer_SaveDynamicRequest(const char* filename , struct AmmServer_DynamicRequest * rqst)
{
    return saveDynamicRequest(filename,rqst->instance,rqst);
}

/*
The following calls are not implemented yet
*/
int AmmServer_GetIntSettingValue(struct AmmServer_Instance * instance,unsigned int set_type)
{
  switch (set_type)
   {
     case AMMSET_PASSWORD_PROTECTION : return instance->settings.PASSWORD_PROTECTION; break;
     case AMMSET_TIMEOUT_SEC         : return varSocketTimeoutREAD_seconds; break;
   };
  return 0;
}

int AmmServer_SetIntSettingValue(struct AmmServer_Instance * instance,unsigned int set_type,int set_value)
{
  switch (set_type)
   {
     case AMMSET_PASSWORD_PROTECTION           :  instance->settings.PASSWORD_PROTECTION=set_value; return 1; break;
     case AMMSET_MAX_POST_TRANSACTION_SIZE     :  instance->settings.MAX_POST_TRANSACTION_SIZE=set_value; return 1; break;
     case AMMSET_RANDOMIZE_ETAG_BEGINNING      :  return cache_RandomizeETAG(instance);  break;
     case AMMSET_TIMEOUT_SEC                   :
                                                  varSocketTimeoutREAD_seconds=set_value;
                                                  varSocketTimeoutWRITE_seconds=set_value;
                                                  return 1;
                                                  break;
   };
  return 0;
}

char * AmmServer_GetStrSettingValue(struct AmmServer_Instance * instance,unsigned int set_type)
{
  switch (set_type)
   {
     case AMMSET_USERNAME_STR :    return instance->settings.USERNAME; break;
     case AMMSET_PASSWORD_STR :    return instance->settings.PASSWORD; break;
     case AMMSET_SSL_CERT_STR :    return instance->settings.SSL_CERT_PATH; break;
     case AMMSET_SSL_KEY_STR  :    return instance->settings.SSL_KEY_PATH;  break;
   };
  return 0;
}

int AmmServer_SetStrSettingValue(struct AmmServer_Instance * instance,unsigned int set_type,const char * set_value)
{
  switch (set_type)
   {
     case AMMSET_USERNAME_STR :  AssignStr(&instance->settings.USERNAME,set_value); return SetUsernameAndPassword(instance,instance->settings.USERNAME,instance->settings.PASSWORD); break;
     case AMMSET_PASSWORD_STR :  AssignStr(&instance->settings.PASSWORD,set_value); return SetUsernameAndPassword(instance,instance->settings.USERNAME,instance->settings.PASSWORD); break;
     case AMMSET_SSL_CERT_STR :  AssignStr(&instance->settings.SSL_CERT_PATH,set_value); instance->settings.ENABLE_HTTPS=1; return 1; break;
     case AMMSET_SSL_KEY_STR  :  AssignStr(&instance->settings.SSL_KEY_PATH, set_value); instance->settings.ENABLE_HTTPS=1; return 1; break;
   };
  return 0;
}

int AmmServer_SelfCheck(struct AmmServer_Instance * instance)
{
  fprintf(stderr,"No Checks Implemented in this version , instance pointer is %p ..\n",instance);
  return 0;
}

//Runs in signal context , so it only does what is async-signal-safe : it raises GLOBAL_KILL_SERVER_SWITCH.
//Every server thread polls that flag and winds down , AmmServer_Running() starts returning 0 , and the
//application's main loop then does its own teardown and calls AmmServer_Stop() from a normal thread.
//A second signal means that did not work out , so we leave immediately.
void AmmServer_GlobalTerminationHandler(int signum)
{
        (void) signum;
        if (GLOBAL_KILL_SERVER_SWITCH) { _exit(1); }
        GLOBAL_KILL_SERVER_SWITCH=1;
}

int AmmServer_RegisterTerminationSignal(void * callback)
{
  //The callback is not called from the signal handler any more ( it never was safe to ) : after a signal
  //AmmServer_Running() returns 0 and the application tears down from its own main loop.
  (void) callback;

  //Note: SIGKILL is deliberately not registered here - POSIX forbids catching, blocking, or ignoring it, so
  //signal(SIGKILL, ...) can never succeed ; attempting it just produced a confusing "cannot handle SIGKILL"
  //warning on every startup for something that isn't actually a runtime problem.
  unsigned int failures=0;
  if (signal(SIGINT, AmmServer_GlobalTerminationHandler)  == SIG_ERR) { AmmServer_Warning("AmmarServer cannot handle SIGINT!\n");  ++failures; }
  if (signal(SIGHUP, AmmServer_GlobalTerminationHandler)  == SIG_ERR) { AmmServer_Warning("AmmarServer cannot handle SIGHUP!\n");  ++failures; }
  if (signal(SIGTERM, AmmServer_GlobalTerminationHandler) == SIG_ERR) { AmmServer_Warning("AmmarServer cannot handle SIGTERM!\n"); ++failures; }
  return (failures==0);
}


/**
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
                                   LAST , SOME GENERIC TOOLS THAT ARE HANDY AND COMMON
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
    -----------------------------------------------------------------------------------------------------------------------------
**/





int AmmServer_ExecuteCommandLineAndRetreiveAllResults(const char *  command , char * what2GetBack , unsigned int what2GetBackMaxSize, unsigned long * what2GetBackSize)
{
  what2GetBack[0]=0;
  what2GetBack[what2GetBackMaxSize-1]=0;

 /* Open the command for reading. */
 FILE * f = popen(command, "r");
 if (f == 0)
       {
         fprintf(stderr,"Failed to run command (%s) \n",command);
         return 0;
       }


  size_t contentSize = fread(what2GetBack, 1 , what2GetBackMaxSize-1, f); //FIX : keep the last byte , output that filled the buffer was left without a null terminator
  what2GetBack[contentSize]=0;
  AmmServer_Warning("%s responded with %u bytes of output",command,contentSize);
  *what2GetBackSize = contentSize;
  //AmmServer_Warning(" got %s ",what2GetBack);

  /* close */
  pclose(f);
  return 1;
}



int AmmServer_ExecuteCommandLineAndRetreiveAllResultsTimed(const char *  command , char * what2GetBack , unsigned int what2GetBackMaxSize, unsigned long * what2GetBackSize,int waitTime)
{
  what2GetBack[0]=0;
  what2GetBack[what2GetBackMaxSize-1]=0;

 /* Open the command for reading. */
 FILE * f = popen(command, "r");
 if (f == 0)
       {
         fprintf(stderr,"Failed to run command (%s) \n",command);
         return 0;
       }
  usleep(waitTime);

  size_t contentSize = fread(what2GetBack, 1 , what2GetBackMaxSize-1, f); //FIX : keep the last byte , output that filled the buffer was left without a null terminator
  what2GetBack[contentSize]=0;
  AmmServer_Warning("%s responded with %u bytes of output",command,contentSize);
  *what2GetBackSize = contentSize;
  //AmmServer_Warning(" got %s ",what2GetBack);

  /* close */
  pclose(f);
  return 1;
}





int AmmServer_ExecuteCommandLineNum(const char *  command , char * what2GetBack , unsigned int what2GetBackMaxSize,unsigned int lineNumber)
{
 /* Open the command for reading. */
 FILE * fp = popen(command, "r");
 if (fp == 0 )
       {
         fprintf(stderr,"Failed to run command (%s) \n",command);
         return 0;
       }

 /* Read the output a line at a time - output it. */
  unsigned int i=0;
  while (fgets(what2GetBack, what2GetBackMaxSize , fp) != 0)
    {
        ++i;
        if (lineNumber==i) { break; }
    }
  /* close */
  pclose(fp);
  return 1;
}

int AmmServer_ExecuteCommandLine(const char *  command , char * what2GetBack , unsigned int what2GetBackMaxSize)
{
  return AmmServer_ExecuteCommandLineNum(command,what2GetBack,what2GetBackMaxSize,1);
}

char * AmmServer_ReadFileToMemory(const char * filename,unsigned int *length )
{
  return astringReadFileToMemory(filename,length);
}

int AmmServer_WriteFileFromMemory(const char * filename,const char * memory , unsigned int memoryLength)
{
  return astringWriteFileFromMemory(filename,memory,memoryLength);
}

int AmmServer_ReplaceVariableInMemoryHandler(struct AmmServer_MemoryHandler * mh,const char * var,const char * value)
{
  return astringInjectDataToMemoryHandler(mh,var,value);
}

int AmmServer_ReplaceAllVarsInMemoryHandler(struct AmmServer_MemoryHandler * mh ,unsigned int instances,const char * var,const char * value)
{
  unsigned int varLength = strlen(var);
  unsigned int valueLength = strlen(value);
  if (varLength>valueLength)
    {
      AmmServer_Warning("AmmServer_ReplaceAllVarsInMemoryHandler is buggy when replacing values smaller than the variable (in our case %u var / %u val)?\n",varLength,valueLength);
      //AmmServer_Warning("AmmServer_ReplaceAllVarsInMemoryHandler is buggy when replacing values smaller than the variable (in our case %u var [%s] / %u val [%s] )?\n",varLength,var,valueLength,value);
    }

  return astringReplaceAllInstancesOfVarInMemoryFile(mh,instances,var,value);
}

int AmmServer_ReplaceAllVarsInDynamicRequest(struct AmmServer_DynamicRequest * dr ,unsigned int instances,const char * var,const char * value)
{

   struct AmmServer_MemoryHandler mh;
   mh.contentSize          = dr->MAXcontentSize;
   mh.contentCurrentLength = dr->contentSize;
   mh.content              = dr->content;

   int status=AmmServer_ReplaceAllVarsInMemoryHandler(&mh,instances,var,value);
     if (status)
     {
      dr->content = mh.content;
      dr->contentSize = mh.contentCurrentLength;
      dr->MAXcontentSize = mh.contentSize;
     }

   return status;
}

void AmmServer_ReplaceCharInString(char * input , char findChar , char replaceWith)
{
  char * cur = input;
  char * inputEnd = input+strlen(input);
  while ( cur < inputEnd )
  {
     if (*cur == findChar ) { *cur = replaceWith; }
     ++cur;
  }
  return ;
}

struct AmmServer_MemoryHandler * AmmServer_AllocateMemoryHandler(unsigned int initialBufferLength, unsigned int growStep)
{
 struct AmmServer_MemoryHandler * mh = ( struct AmmServer_MemoryHandler * ) malloc(sizeof(struct AmmServer_MemoryHandler));

 if (mh!=0)
 {
  unsigned long allocationSize = initialBufferLength * sizeof(char);
  mh->content = (char*) malloc(allocationSize);
  if (mh->content!=0)
    {
     mh->contentSize = initialBufferLength;
     mh->contentGrowthStep = growStep;
     mh->contentCurrentLength = initialBufferLength;
     return mh;
    } else
    {
     AmmServer_Error("Could not allocate the buffer of the allocated memory handler\n");
     safeFree(mh,sizeof(struct AmmServer_MemoryHandler)); //FIX : this cleared as many bytes as the buffer that could not be allocated
    }
 } else
 { AmmServer_Error("Could not allocate a memory handler of %u bytes length\n",initialBufferLength); }

 return 0;
}

struct AmmServer_MemoryHandler *  AmmServer_ReadFileToMemoryHandler(const char * filename)
{
  struct AmmServer_MemoryHandler * mh = ( struct AmmServer_MemoryHandler * ) malloc(sizeof(struct AmmServer_MemoryHandler));

  if (mh!=0)
  {
   mh->content = AmmServer_ReadFileToMemory(filename,&mh->contentSize);
   mh->contentCurrentLength = mh->contentSize;

   if (mh->content!=0)
   {
     return mh;
   } else
   {
     AmmServer_Error("AmmServer_ReadFileToMemory could not allocate memory\n");
     free(mh);
   }
  } else
  {  AmmServer_Error("AmmServer_ReadFileToMemoryHandler could not allocate memory to hold copy..");  }

  return 0;
}

struct AmmServer_MemoryHandler * AmmServer_CopyMemoryHandler(struct AmmServer_MemoryHandler * inpt)
{
  if (inpt==0)          { AmmServer_Warning("AmmServer_CopyMemoryHandler can't copy a null memory handler..");      return 0; }

  struct AmmServer_MemoryHandler * mh = ( struct AmmServer_MemoryHandler * ) malloc(sizeof(struct AmmServer_MemoryHandler));

  if (mh==0)            { AmmServer_Error("AmmServer_CopyMemoryHandler could not allocate memory to hold copy..");  return 0; }

  mh->contentCurrentLength = inpt->contentCurrentLength;
  mh->contentSize = inpt->contentSize ;

   if (inpt->content==0)
      {
        mh->content=0;
      }
       else
      {
        mh->content = (char *) malloc(sizeof(char) * (inpt->contentSize+1) );
        if (mh->content==0) { AmmServer_Error("AmmServer_CopyMemoryHandler could not allocate memory to hold copy..");  free(mh); return 0; }
        memcpy(mh->content,inpt->content,inpt->contentSize);
        mh->content[inpt->contentSize]=0; //Null Terminate it..
      }

   return mh;
}

int filterStringForShellInjection(char * buffer , unsigned int bufferSize)
{
  if (buffer==0) { return 0; }

  //Wrap the whole string in single quotes , escaping any embedded single quote as '\'' ( close the quote ,
  //append a backslash-escaped literal quote , reopen the quote ). This is the standard , complete way to make
  //an arbitrary byte string safe as a single POSIX shell argument - single quotes preserve every other
  //character completely literally ( including whitespace, $, `, \, newlines, etc ) , so unlike a blacklist of
  //"dangerous" characters , nothing else needs special-casing. In place is done via a scratch buffer since
  //escaping only ever grows the string, and we refuse to silently truncate a security-relevant transform if it
  //doesn't fit the caller's buffer - the caller should size buffer generously or check the return value.
  unsigned int originalLength = strlen(buffer);

  unsigned int i=0;
  unsigned int requiredLength=2; // opening + closing quote
  for (i=0; i<originalLength; i++) { requiredLength += (buffer[i]=='\'') ? 4 : 1; }

  if (requiredLength >= bufferSize)
  {
    AmmServer_Error("filterStringForShellInjection : escaped string would need %u bytes , buffer is only %u - refusing to truncate a shell argument",requiredLength,bufferSize);
    return 0;
  }

  char * scratch = (char*) malloc(requiredLength+1);
  if (scratch==0) { AmmServer_Error("filterStringForShellInjection : out of memory"); return 0; }

  unsigned int outPos=0;
  scratch[outPos++]='\'';
  for (i=0; i<originalLength; i++)
  {
    if (buffer[i]=='\'')
     { scratch[outPos++]='\''; scratch[outPos++]='\\'; scratch[outPos++]='\''; scratch[outPos++]='\''; }
    else
     { scratch[outPos++]=buffer[i]; }
  }
  scratch[outPos++]='\'';
  scratch[outPos]=0;

  memcpy(buffer,scratch,outPos+1);
  free(scratch);
  return 1;
}


int filterStringForHtmlInjection(char * buffer , unsigned int bufferSize)
{
  if (buffer==0) { return 0; }

  //AmmServer_HTMLEscape() already does the real entity-escaping work correctly ( &,<,>,",' -> entities , never
  //emits a partial entity ) - reuse it instead of re-implementing HTML escaping a second time. It needs a
  //separate output buffer since escaping only ever grows a string , so escape into a worst-case-sized scratch
  //buffer ( every byte becomes the longest entity , &quot; / &#39; , 6 bytes ) and copy back only if the result
  //actually fits the caller's buffer - refusing to silently truncate a security-relevant transform.
  unsigned int originalLength = strlen(buffer);
  unsigned int worstCaseLength = originalLength*6+1;

  char * scratch = (char*) malloc(worstCaseLength);
  if (scratch==0) { AmmServer_Error("filterStringForHtmlInjection : out of memory"); return 0; }

  unsigned int escapedLength = AmmServer_HTMLEscape(buffer,scratch,worstCaseLength);

  if (escapedLength >= bufferSize)
  {
    AmmServer_Error("filterStringForHtmlInjection : escaped string needs %u bytes , buffer is only %u - refusing to truncate",escapedLength,bufferSize);
    free(scratch);
    return 0;
  }

  memcpy(buffer,scratch,escapedLength+1);
  free(scratch);
  return 1;
}

int AmmServer_FreeMemoryHandler(struct AmmServer_MemoryHandler ** mh)
{
  if (*mh==0) { return 0; }

  struct AmmServer_MemoryHandler * tmp = *mh;
  if (tmp->content!=0)
   {
    free(tmp->content);
    tmp->content=0;
   }
  free(*mh);
  return 0;
}

int AmmServer_ConvertBufferToMemoryHandler(struct AmmServer_MemoryHandler * mh, unsigned char * buffer,unsigned int bufferLength)
{
  if (mh==0) { return 0; }
  mh->content = (char*) buffer;
  mh->contentSize = bufferLength;
  mh->contentCurrentLength = bufferLength;
  return 1;
}


const char * AmmServer_GetDirectoryFromPath(char * path) { return dirname(path); }
const char * AmmServer_GetBasenameFromPath(char * path)  { return basename(path); }
const char * AmmServer_GetExtensionFromPath(char * path)
{
 char * bname = basename(path);
 const char *dot = strrchr(bname, '.');
 if(!dot || dot == bname) return "";
 return dot + 1;
}

int AmmServer_EraseFile(const char * filename)       { return EraseFileAmmServ(filename); }
int AmmServer_DirectoryExists(const char * filename) { return DirectoryExistsAmmServ(filename); }
int AmmServer_FileExists(const char * filename)      { return FileExistsAmmServ(filename);      }
int AmmServer_FileIsText(const char * filename)      { return CheckIfFileIsText(filename);      }
int AmmServer_FileIsAudio(const char * filename)     { return CheckIfFileIsAudio(filename);     }
int AmmServer_FileIsImage(const char * filename)     { return CheckIfFileIsImage(filename);     }
int AmmServer_FileIsVideo(const char * filename)     { return CheckIfFileIsVideo(filename);     }
int AmmServer_FileIsFlash(const char * filename)     { return CheckIfFileIsFlash(filename);     }


unsigned int AmmServer_StringIsHTMLSafe( const char * str)
{
  unsigned int i=0;
  while(i<strlen(str)) { if ( ( str[i]<'!' ) || ( str[i]=='<' ) || ( str[i]=='>' ) ) { return 0;} ++i; }
  return 1;
}

unsigned int AmmServer_HTMLEscape(const char * input , char * output , unsigned int outputMaxSize)
{
  if ( (input==0) || (output==0) || (outputMaxSize==0) ) { return 0; }

  unsigned int inputLength = strlen(input);
  unsigned int outPos=0;
  unsigned int i=0;

  while (i<inputLength)
  {
    const char * entity=0;
    unsigned int entityLength=0;

    switch (input[i])
    {
      case '&'  : entity="&amp;";  entityLength=5; break;
      case '<'  : entity="&lt;";   entityLength=4; break;
      case '>'  : entity="&gt;";   entityLength=4; break;
      case '"'  : entity="&quot;"; entityLength=6; break;
      case '\'' : entity="&#39;";  entityLength=5; break;
      default   : entity=0;                        break;
    }

    if (entity!=0)
    {
      if (outPos+entityLength >= outputMaxSize) { break; } //Would overflow ( or leave no room for the NUL ) , stop here
      memcpy(output+outPos,entity,entityLength);
      outPos+=entityLength;
    } else
    {
      if (outPos+1 >= outputMaxSize) { break; }
      output[outPos]=input[i];
      ++outPos;
    }

    ++i;
  }

  output[outPos]=0;
  return outPos;
}

unsigned int AmmServer_StringHasSafePath( const char * directory , const char * filenameUNSANITIZEDString)
{
  const char * str = filenameUNSANITIZEDString;
  if ( (directory==0) || (str==0) || (strlen(str)==0) ) { return 0; }

  //Original character blacklist - kept exactly as-is so nothing that used to pass or fail changes behavior.
  //Notably this already rejects every '/' , so a filename containing an actual multi-component traversal
  //sequence ( "../../etc/passwd" ) can never reach the check below in the first place.
  unsigned int i=0;
  while(i<strlen(str)) { if (  ( str[i]<'!' ) || ( str[i]=='\\' ) || ( str[i]=='%' ) || ( str[i]=='/' ) ) { return 0;} ++i; }

  //What the blacklist above does NOT catch , because neither char is individually "dangerous" : a filename
  //that is literally ".." ( two dots , no slash ) sails through it untouched , and directory+"/"+".." resolves
  //to the parent of `directory` - handing back whatever's stored one level up. This is exactly the "also use
  //directory" half of the original TODO. PathResolvesWithinDirectory() ( tools/http_tools.c ) does the real ,
  //canonical , symlink-free containment check - shared with the one-time check file_caching.c now also does
  //when a request causes a new file to be read off disk for the first time, so there's a single implementation
  //of this logic instead of two , purely additive on top of the blacklist above ( can only reject MORE than
  //before , never accept something the blacklist would already have rejected ).
  char candidate[PATH_MAX];
  snprintf(candidate,PATH_MAX,"%s/%s",directory,str);
  return PathResolvesWithinDirectory(directory,candidate);
}
