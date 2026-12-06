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

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <errno.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/uio.h>

#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <pthread.h>
#include <sys/epoll.h>

#include "threadedServer.h"



#include "../network/openssl_server.h"


#include "../tools/directory_lists.h"
#include "../network/file_server.h"
#include "../network/sendHTTPHeader.h"
#include "../header_analysis/http_header_analysis.h"
#include "../tools/http_tools.h"
#include "../tools/logs.h"
#include "../cache/file_caching.h"
#include "../server_configuration.h"

#include "../threads/freshThreads.h"
#include "../threads/prespawnedThreads.h"
#include "../threads/threadInitHelper.h"

#include "../cache/client_list.h"
#include "../cache/session_list.h"
#include "../cache/dynamic_requests.h"

#include "epollFastPathServer.h"
#include "epollAPIServer.h"
#include "uringAPIServer.h"

//FIX : value the server thread leaves in PassToHTTPThread::keep_var_on_stack when socket()/bind()/listen() failed
//( 1 = parent waiting , 2 = started fine , see threadInitHelper.h )
#define SERVER_THREAD_FAILED_TO_START 3

int ThreadedHTTPServerIsRunning(struct AmmServer_Instance * instance)
{
  if (instance==0) { return 0; } //We can't be running not even the instance is allocated..
  return instance->server_running;
}

/*
  -----------------------------------------------------------------
  -----------------------------------------------------------------
          ||                                             ||
          ||            MAIN HTTP SERVER THREAD          ||
          ||                                             ||
  -----------------------------------------------------------------
  -----------------------------------------------------------------

*/


#if WORKAROUND_REALLOCATION_R_X86_64_PC32_GCC_ERROR
static int signalChildFinishedWithParentMessageLocal(volatile int * childSwitch)
{
    *childSwitch=2;
    if (*childSwitch!=2) { errorID(ASV_ERROR_REALLOCATION_R_X86_64_PC32_GCC_ERROR); return 0; }
    return 1;
}
#endif // WORKAROUND_REALLOCATION_GCC_ERROR


//Epoll accept layer : a connection accepted from a slow/idle client would otherwise tie up a whole worker thread
//blocked in recv() until it finally sends something. Instead we hand freshly accepted sockets to this epoll set
//and only pull them out to a prespawned/fresh worker ( same dispatch as always ) once they actually have a byte
//ready to read - an idle connection costs an fd and a small heap struct while it waits, not a thread.
//Set to 0 to disable entirely ; drain_and_dispatch then falls straight back to dispatching every accept directly.
#define ACCEPT_EPOLL_LAYER_ENABLED 1
#define MAX_EPOLL_EVENTS_PER_WAIT 256

//Epoll fast path : once a connection is sitting in the accept epoll layer with a byte ready to read , a simple
//cached-static GET/HEAD request ( no Range/ETag/compression/auth/query-string , see epollFastPathServer.c ) gets
//served directly from THIS thread - never touching a worker thread at all. Anything not obviously simple falls
//back to dispatch_accepted_client exactly as if this were disabled. Set to 0 to disable entirely.
#define EPOLL_FASTPATH_STATIC_ENABLED 1

struct PendingAccept
{
    enum EpollEventKind kind; //Always EPOLL_EVENT_KIND_PENDING_ACCEPT ; must stay the first field , see threadedServer.h
    int clientsock;
    struct sockaddr_in client;
    unsigned int clientlen;
    int is_ssl_connection;
    //Every connection parked in the epoll set is also on this list , the only way to find the ones that never
    //sent a byte when the server stops ( an epoll set cannot be enumerated ).
    struct AmmServer_Instance * instance;
    struct PendingAccept * previous;
    struct PendingAccept * next;
};

static pthread_mutex_t pendingAcceptsMutex = PTHREAD_MUTEX_INITIALIZER;
static struct PendingAccept * pendingAccepts = 0;

static void pendingAccept_Link(struct PendingAccept * pending)
{
  pthread_mutex_lock(&pendingAcceptsMutex);
  pending->previous=0;
  pending->next=pendingAccepts;
  if (pendingAccepts!=0) { pendingAccepts->previous=pending; }
  pendingAccepts=pending;
  pthread_mutex_unlock(&pendingAcceptsMutex);
}

static void pendingAccept_Unlink(struct PendingAccept * pending)
{
  pthread_mutex_lock(&pendingAcceptsMutex);
  if (pending->previous!=0) { pending->previous->next=pending->next; } else { pendingAccepts=pending->next; }
  if (pending->next!=0)     { pending->next->previous=pending->previous; }
  pthread_mutex_unlock(&pendingAcceptsMutex);
}

//Closes the connections of an instance that were still waiting for their first byte , called once its accept
//and epoll threads are gone.
static void pendingAccept_CloseAll(struct AmmServer_Instance * instance)
{
  pthread_mutex_lock(&pendingAcceptsMutex);
  struct PendingAccept * pending = pendingAccepts;
  while (pending!=0)
   {
     struct PendingAccept * next = pending->next;
     if (pending->instance==instance)
      {
        if (pending->previous!=0) { pending->previous->next=pending->next; } else { pendingAccepts=pending->next; }
        if (pending->next!=0)     { pending->next->previous=pending->previous; }
        close(pending->clientsock);
        free(pending);
      }
     pending=next;
   }
  pthread_mutex_unlock(&pendingAcceptsMutex);
}

static void dispatch_accepted_client(struct AmmServer_Instance * instance,int clientsock,struct sockaddr_in client,unsigned int clientlen,int is_ssl_connection)
{
     #if SINGLE_THREAD_MODE
        if (SingleThreadToServeNewClient(instance,clientsock,client,clientlen,is_ssl_connection))
        {
          // This request got served by a freshly spawned thread..!
          // Nothing to do here , proceeding to the next incoming connection..
          // if we failed then nothing can be done for this client
        } else
        {
            errorID(ASV_ERROR_OUT_OF_RESOURCES_TO_ACCOMODATE_CLIENT);
            fprintf(stderr,"Server Thread : Couldn't serve client ( we are on single thread mode ) \n");
            close(clientsock);
            usleep(100);
        }
     #else
       #if DEBUG_MESSAGES
       fprintf(stderr,"Server Thread : Accepted new client , now deciding on prespawned vs freshly spawned.. \n");
       #endif // DEBUG_MESSAGES
       if (UsePreSpawnedThreadToServeNewClient(instance,clientsock,client,clientlen,instance->webserver_root,instance->templates_root,is_ssl_connection))
        {
          // This request got served by a prespawned thread..!
        } else
        if (SpawnThreadToServeNewClient(instance,clientsock,client,clientlen,is_ssl_connection))
        {
          // This request got served by a freshly spawned thread..!
        } else
        {
            errorID(ASV_ERROR_OUT_OF_RESOURCES_TO_ACCOMODATE_CLIENT);
            close(clientsock);
            usleep(10000);
        }
     #endif // SINGLE_THREAD_MODE
}

static void * EpollAcceptLayerThread(void * ptr)
{
  struct AmmServer_Instance * instance = (struct AmmServer_Instance *) ptr;
  struct epoll_event events[MAX_EPOLL_EVENTS_PER_WAIT];

  while ( (instance->stop_server==0) && (GLOBAL_KILL_SERVER_SWITCH==0) )
   {
     int n = epoll_wait(instance->accept_epoll_fd,events,MAX_EPOLL_EVENTS_PER_WAIT,1000); // 1s timeout to recheck stop_server
     if (n<0) { if (errno==EINTR) { continue; } break; } // most likely accept_epoll_fd got closed during shutdown

     int i=0;
     for (i=0;i<n;i++)
      {
        enum EpollEventKind kind = *(enum EpollEventKind *) events[i].data.ptr;

        if (kind==EPOLL_EVENT_KIND_FASTPATH_WRITE)
         { //A previous EpollFastPath_TryServe() hit EAGAIN partway through a response ; this is it becoming
           //writable again. Ownership of the pointer moves to EpollFastPath_ResumeWrite , which frees it.
           EpollFastPath_ResumeWrite(instance,events[i].data.ptr);
           continue;
         }

        if (kind==EPOLL_EVENT_KIND_API_CONNECTION)
         { //API mode ( AmmServer_SetAPIHandler ) : this connection lives in this epoll set from accept to
           //close and is answered from right here , never by a worker thread. See epollAPIServer.h .
           EpollAPI_HandleEvent(instance,events[i].data.ptr,(unsigned int) events[i].events);
           continue;
         }

        struct PendingAccept * pending = (struct PendingAccept *) events[i].data.ptr;
        epoll_ctl(instance->accept_epoll_fd,EPOLL_CTL_DEL,pending->clientsock,0); // ownership moves on from here

        int clientsock=pending->clientsock;
        struct sockaddr_in client=pending->client;
        unsigned int clientlen=pending->clientlen;
        int is_ssl_connection=pending->is_ssl_connection;
        pendingAccept_Unlink(pending);
        free(pending);

        #if EPOLL_FASTPATH_STATIC_ENABLED
        //Try to serve simple cached static GET/HEAD requests without ever touching a worker thread. This only
        //runs for brand new accepts here ; a connection already served once ( fast path or worker ) that has
        //more work goes straight to a worker thread instead of coming back through this shared epoll thread -
        //see the comment at the top of epollFastPathServer.c for why.
        if ( (!is_ssl_connection) && (EpollFastPath_TryServe(instance,clientsock)) ) { continue; }
        #endif // EPOLL_FASTPATH_STATIC_ENABLED

        dispatch_accepted_client(instance,clientsock,client,clientlen,is_ssl_connection);
      }
   }

  return 0;
}

static void drain_and_dispatch(struct AmmServer_Instance * instance,int listener_sock,int is_ssl_connection)
{
  while (1)
  {
    struct sockaddr_in client;
    unsigned int clientlen = sizeof(struct sockaddr_in);
    bzero(&client,clientlen);

    int clientsock = accept4(listener_sock,(struct sockaddr *)&client,&clientlen,SOCK_CLOEXEC);
    if (clientsock < 0)
      {
        if ( (errno==EAGAIN) || (errno==EWOULDBLOCK) ) { break; } // normal drain, backlog is empty
        if ( errno==ECONNABORTED )                     { continue; }
        if ( errno==EINTR )                             { break; }

        if ( (errno==EMFILE) || (errno==ENFILE) )
         {
           //Out of file descriptors : every one we have is already a connection being served. Accepting is
           //hopeless until one of them closes, and the listening socket stays readable the entire time with
           //that unacceptable connection sitting in its backlog - so the 1ms retry below would spin this
           //loop, and one unbuffered stderr line per attempt, against the very connections we still have.
           //Back off and shed load instead : a client that cannot be accepted times out, which is the only
           //honest answer once there is no descriptor left to give it.
           static time_t lastExhaustionReport = 0;
           time_t rightNow = time(0);
           if (rightNow != lastExhaustionReport)
            {
              lastExhaustionReport = rightNow; //at most one line a second , however long this lasts
              errorID(ASV_ERROR_OUT_OF_RESOURCES_TO_ACCOMODATE_CLIENT);
            }
           usleep(50000);
           break;
         }

        errorID(ASV_ERROR_FAILED_TO_ACCEPT);
        usleep(1000);
        break;
      }

      //API mode keeps every connection in the epoll layer for its whole life instead of only until its first
      //byte arrives , so it is adopted here and never reaches a worker thread at all.
      if ( (instance->apiHandler!=0) && (instance->accept_epoll_fd>=0) && (!is_ssl_connection) )
       {
         if (EpollAPI_AdoptConnection(instance,clientsock)) { continue; }
         close(clientsock); //nothing else can serve it in API mode
         continue;
       }

      //Successfully accepting..! Hand it to the epoll accept layer if it's running , so it doesn't cost a worker
      //thread until it actually has a byte to read ; falls back to dispatching directly if that's unavailable.
      if (instance->accept_epoll_fd>=0)
       {
         struct PendingAccept * pending = (struct PendingAccept *) malloc(sizeof(struct PendingAccept));
         if (pending!=0)
          {
            pending->kind=EPOLL_EVENT_KIND_PENDING_ACCEPT;
            pending->clientsock=clientsock;
            pending->client=client;
            pending->clientlen=clientlen;
            pending->is_ssl_connection=is_ssl_connection;
            pending->instance=instance;
            pendingAccept_Link(pending); //before epoll can hand it to the other thread

            struct epoll_event ev={0};
            ev.events = EPOLLIN|EPOLLONESHOT;
            ev.data.ptr = pending;
            if (epoll_ctl(instance->accept_epoll_fd,EPOLL_CTL_ADD,clientsock,&ev)==0) { continue; } // handed off

            pendingAccept_Unlink(pending);
            free(pending); // epoll_ctl failed - fall through to dispatching it directly below
          }
       }

      dispatch_accepted_client(instance,clientsock,client,clientlen,is_ssl_connection);
  } // drain until EAGAIN
}


void * MainThreadedHTTPServerThread (void * ptr)
{
  struct PassToHTTPThread * context = (struct PassToHTTPThread *) ptr;
  if (context==0) { fprintf(stderr,"Error , HTTPServerThread called without a context\n"); /*We dont have a context , so we cant signal anything :P */ return 0; }


  unsigned int serverlen = sizeof(struct sockaddr_in);
  struct sockaddr_in server;

  struct AmmServer_Instance * instance = context->instance;
  if (instance==0) { errorID(ASV_ERROR_INSTANCE_NOT_ALLOCATED); context->keep_var_on_stack=2;  return 0; }
  //fprintf(stderr,"HTTPServerThread instance pointing @ %p \n",instance);




   /* SSL context is initialized before the thread starts, in AmmServer_Start
      or AmmServer_StartWithArgs, once cert/key paths are known. */
   instance->sslAvailable = (instance->sslAvailable != 0);




  int serversock = socket(AF_INET, SOCK_STREAM, 0);
    if ( serversock < 0 )
       {
         errorID(ASV_ERROR_FAILED_TO_SOCKET);
         instance->server_running=0;
         instance->stop_server=2;
         context->keep_var_on_stack=SERVER_THREAD_FAILED_TO_START; //FIX : tell the parent we failed , see StartThreadedHTTPServer()
         return 0;
       }
  instance->serversock = serversock;

  bzero(&server,serverlen);

  unsigned int bindingPort = context->port;
  char bindingIP[MAX_IP_STRING_SIZE]={0};
  snprintf(bindingIP,MAX_IP_STRING_SIZE,"%s",context->ip);

  server.sin_family = AF_INET;/* set the type of connection to TCP/IP */
  server.sin_port = htons(context->port);     /* set the server port number */
   //server.sin_addr.s_addr = INADDR_ANY;   or  server.sin_addr.s_addr = htonl(INADDR_ANY); <- which of the 2 is correct ?
  if ( strlen(bindingIP)==0 )             {
                                            fprintf(stderr,"Trying to bind to INADDR_ANY\n");
                                            server.sin_addr.s_addr = htonl(INADDR_ANY); /* set our address to any interface */
                                          } else
  if ( strcmp(bindingIP,"0.0.0.0")==0 )   {
                                            fprintf(stderr,"Trying to bind to INADDR_ANY\n");
                                            server.sin_addr.s_addr = htonl(INADDR_ANY); /* set our address to any interface */
                                          } else
                                          {
                                            fprintf(stderr,"Trying to bind to %s:%u ",bindingIP,bindingPort);
                                            server.sin_addr.s_addr = inet_addr(bindingIP);
                                          }

  /*
    FIX (failed bind reported as a successful start) : The parent used to be signalled right here , BEFORE bind() ,
    so StartThreadedHTTPServer() returned success and AmmServer_Start() handed back a "valid" instance even when the
    port was taken. Everything this thread needs from the parent's stack ( port , ip ) has already been copied into
    locals above , so the parent is now only signalled once bind() and listen() have succeeded , or with
    SERVER_THREAD_FAILED_TO_START when they did not.
  */


  //We bind to our port..!
  //While this is relatively straight forward ( a.k.a. one bind(...) call some times between subsequent restarts the socket cannot be binded and also there are issues with permissions
  //needed for binding ports lower than a thousand ..! , so we try to sense all of these things here..
  // -------------------------------------------------------------------------------------------------------------
  unsigned int bindTries = 0;

  //SO_REUSEADDR allows to bind an address that previously had TCP connections stuck at TIME_WAIT , we definately want to have this
  //since this allows subsequent runs of the web server
  int yes = 1;
  if ( setsockopt(serversock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(int)) < 0  )
      {
          //"Error setting SO_REUSEADDR socket ( does the OS not support it ? ), this might cause problems rebinding.."
          errorID(ASV_ERROR_ERROR_SETTING_SOCKET_OPTIONS);
      }
  if ( setsockopt(serversock, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(int)) < 0  )
      {
          errorID(ASV_ERROR_ERROR_SETTING_SOCKET_OPTIONS);
      }
  //SO_REUSEPORT ( AmmServer_StartAPIOnRingsReusingPort ) lets every process that also sets it bind this same ip:port ,
  //with the kernel spreading new connections over all of them. It has to be set before bind or it does nothing.
  if ( (instance->reusePort) && ( setsockopt(serversock, SOL_SOCKET, SO_REUSEPORT, &yes, sizeof(int)) < 0 ) )
      {
          errorID(ASV_ERROR_ERROR_SETTING_SOCKET_OPTIONS);
      }

  fprintf(stderr,"Binding (%s:%u) / pid %u uid %u.. \n",bindingIP,bindingPort,getpid(),getuid());
  while (
          ( bind(serversock,(struct sockaddr *) &server,serverlen) < 0 ) &&
          ( bindTries < MAX_TRIES_TO_BIND_TO_PORT )
        )
  {
      usleep(DELAY_TRY_BINDING_TO_PORT);
      ++bindTries;
      fprintf(stderr,"Try to bind web server (%s:%u) failed , try %u/%u \n",bindingIP,bindingPort,bindTries,(unsigned int) MAX_TRIES_TO_BIND_TO_PORT);
  }

   if (bindTries>=MAX_TRIES_TO_BIND_TO_PORT)
     {
       if ( (getuid()!=0) && (bindingPort<1000) )
              { errorID(ASV_ERROR_BINDING_ROOTUID_MASTER_PORT);                  } else
              { errorID(ASV_ERROR_BINDING_MASTER_PORT);                          }
      close(serversock);
      //FIX : do not leave a closed descriptor number behind , StopThreadedHTTPServer() used to shutdown() it later ,
      //by which time the same number could belong to an unrelated file or socket
      instance->serversock=-1;
      instance->server_running=0;
      instance->stop_server=2;
      context->keep_var_on_stack=SERVER_THREAD_FAILED_TO_START; //FIX : tell the parent we failed , see above
      return 0;
    }
  // -------------------------------------------------------------------------------------------------------------
  // Done binding ..
  // -------------------------------------------------------------------------------------------------------------

  //MAX_CLIENT_THREADS <- this could also be used instead of MAX_CLIENTS_LISTENING_FOR
  //I am trying a larger listen queue to hold incoming connections regardless of the serving threads
  //so that they will be used later
  if ( listen(serversock,MAX_CLIENTS_LISTENING_FOR /*MAX_CLIENT_THREADS*/) < 0 )  //Note that we are listening for a max number of clients as big as our maximum thread number..!
         {
           errorID(ASV_ERROR_FAILED_TO_LISTEN);
           close(serversock);
           instance->serversock=-1; //FIX : see the bind failure above
           instance->server_running=0;
           instance->stop_server=2;
           context->keep_var_on_stack=SERVER_THREAD_FAILED_TO_START; //FIX : tell the parent we failed
           return 0;
         }

  //FIX : Only now that the socket is bound and listening do we let the parent continue ( and report success ).
  //The parent's context is not touched after this point.
  #if WORKAROUND_REALLOCATION_R_X86_64_PC32_GCC_ERROR
    signalChildFinishedWithParentMessageLocal(&context->keep_var_on_stack);
  #else
   signalChildFinishedWithParentMessage(&context->keep_var_on_stack);
  #endif // WORKAROUND_REALLOCATION_GCC_ERROR
  context=0;

  int serversock_flags = fcntl(serversock,F_GETFL,0);
  fcntl(serversock,F_SETFL,serversock_flags|O_NONBLOCK);



  //If we made it this far , it means we got ourselves the port we wanted and we can start serving requests , but before we do that..
  //The next call Pre"forks" a number of threads specified in configuration.h ( MAX_CLIENT_PRESPAWNED_THREADS )
  //They can reduce latency by up tp 10ms on a Raspberry Pi , without any side effects..
  PreSpawnThreads(instance);

  //API mode on a ring owns the listening socket outright : the ring does the accepting and the serving , so
  //neither the epoll layer below nor the accept loop further down runs at all. A ring that cannot be set up
  //( too old a kernel , or io_uring unavailable ) leaves everything exactly as it was.
  int apiRingIsServing = 0;
  if ( (instance->apiHandler!=0) && (instance->apiRingCount>0) )
   {
     apiRingIsServing = UringAPI_Start(instance,serversock,instance->apiRingCount);
     if (!apiRingIsServing) { fprintf(stderr,"API mode : no io_uring here , serving from the epoll layer instead\n"); }
   }

  #if ACCEPT_EPOLL_LAYER_ENABLED
  if (!apiRingIsServing)
  {
  instance->accept_epoll_fd = epoll_create1(EPOLL_CLOEXEC);
  if (instance->accept_epoll_fd<0)
   {
     fprintf(stderr,"Failed to create the accept epoll layer , falling back to dispatching every accept directly\n");
     instance->accept_epoll_fd=-1;
   }
  else if (pthread_create(&instance->accept_epoll_thread_id,0,EpollAcceptLayerThread,(void*)instance)!=0)
   {
     fprintf(stderr,"Failed to start the accept epoll layer thread , falling back to dispatching every accept directly\n");
     close(instance->accept_epoll_fd);
     instance->accept_epoll_fd=-1;
   }
  }
  #endif // ACCEPT_EPOLL_LAYER_ENABLED

  /* sslserversock is bound by the main thread in AmmServer_Start/StartWithArgs
     after ASRV_SSL_InitContext completes. We just use it here if it is ready. */
  fprintf(stderr, "SSL accept loop: serversock=%d sslserversock=%d sslAvailable=%d\n",
          serversock, instance->sslserversock, instance->sslAvailable);

  if (apiRingIsServing)
   {
     //The ring thread is the server. Waiting on it keeps this thread at no cost at all , where polling a
     //stop flag would wake it up forever for nothing.
     UringAPI_Wait(instance);
   } else
  while ( (instance->server_running) && (instance->stop_server==0) && (GLOBAL_KILL_SERVER_SWITCH==0) )
  {
    /* Use select() with a 1s timeout so stop_server is checked regularly */
    fd_set readfds;
    FD_ZERO(&readfds);
    FD_SET(serversock, &readfds);
    int maxfd = serversock;
    #if USE_OPENSSL
    if (instance->sslserversock >= 0)
    {
        FD_SET(instance->sslserversock,&readfds);
        if (instance->sslserversock>maxfd) maxfd=instance->sslserversock;
    }
    #endif // USE_OPENSSL
    struct timeval tv={1,0};
    int sel = select(maxfd+1,&readfds,NULL,NULL,&tv);
    if (sel < 0) { perror("select"); continue; }
    if (sel == 0) { continue; } // timeout — recheck stop_server

    #if USE_OPENSSL
    if (instance->sslserversock >= 0 && FD_ISSET(instance->sslserversock,&readfds))
    {
        drain_and_dispatch(instance,instance->sslserversock,1);
    }
    #endif // USE_OPENSSL
    if (FD_ISSET(serversock,&readfds))
    {
        drain_and_dispatch(instance,serversock,0);
    }
 }
  instance->server_running=0;
  instance->stop_server=2;

  warningID(ASV_WARNING_SERVER_STOPPED);
  instance->serversock=-1; //FIX : the descriptor number is about to be reused by the OS , see StopThreadedHTTPServer()
  close(serversock);
  //pthread_exit(0);

  //StopThreadedHTTPServer joins this thread
  return 0;
}




int StartThreadedHTTPServer(struct AmmServer_Instance * instance,const char * ip,unsigned int port,const char * root_path,const char * templates_path)
{
  if (instance==0) { fprintf(stderr,"StartHTTPServer called with an unallocated instance \n"); return 0; }


  instance->prespawned_pool = (void *) malloc( sizeof(struct PreSpawnedThread) * MAX_CLIENT_PRESPAWNED_THREADS);
  if (!instance->prespawned_pool) { fprintf(stderr,"AmmServer_Start failed to allocate %u records for a prespawned thread pool\n",MAX_CLIENT_PRESPAWNED_THREADS);  } else
                                  {
                                    if (MAX_CLIENT_PRESPAWNED_THREADS>0)
                                     {
                                      memset(instance->prespawned_pool,0,sizeof(struct PreSpawnedThread)*MAX_CLIENT_PRESPAWNED_THREADS);
                                     }
                                  }

  //Since this webserver is "serious-stuff" we may want to increase its priority..
   if ( CHANGE_PRIORITY != 0 )
    { if ( nice(CHANGE_PRIORITY) == -1 ) { fprintf(stderr,"Error changing process priority to %i \n",CHANGE_PRIORITY); } else
                                         { fprintf(stderr,"Changed priority to %i \n",CHANGE_PRIORITY); } }
  //-------------------------------------------------------------------------------------------------------------

  instance->clientList  = clientList_initialize(instance->instanceName);
  //instance->sessionList is owned by main.c ( created before this call , closed in AmmServer_Stop )

  int retres=0;
  volatile struct PassToHTTPThread context={ 0 };
  //memset((void*) &context,0,sizeof(context));

   context.port=port;
   context.instance = instance; //Also pass instance on new thread..
   context.keep_var_on_stack=1;

   context.ip[0]=0;
   if (ip!=0) { snprintf((char*) context.ip,MAX_IP_STRING_SIZE,"%s",ip); }

   instance->server_running=1;
   instance->pause_server=0;
   instance->stop_server=0;

   snprintf((char*) instance->webserver_root,MAX_FILE_PATH,"%s",root_path);
   snprintf((char*) instance->templates_root,MAX_FILE_PATH,"%s",templates_path);


   //fprintf(stderr,"StartHTTPServer instance pointing @ %p \n",instance);
   /*
   pthread_attr_init(&instance->attr);
   size_t stacksize;
   pthread_attr_getstacksize(&instance->attr, &stacksize);
   fprintf(stderr,"pthread_attr_getstacksize(%u , %u MB )\n",stacksize, (stacksize/(1024*1024)) );

   stacksize = 16  * 1024 * 1024 ;
   fprintf(stderr,"pthread_attr_setstacksize(%u , %u MB )\n",stacksize, (stacksize/(1024*1024)) );
   pthread_attr_setstacksize(&instance->attr, stacksize);
   pthread_attr_setdetachstate(&instance->attr, PTHREAD_CREATE_DETACHED );
   */

  //Creating the main WebServer thread..
  //It will bind the ports and start receiving requests and pass them over to new and prespawned threads
   retres = pthread_create( &instance->server_thread_id , 0 /*&instance->attr*/ ,MainThreadedHTTPServerThread,(void*) &context);

   //If pthread_creation was a success, we wait for the new thread to get its configuration parameters..

   if ( retres==0 )
     {
         //parentKeepMessageOnStackUntilReady(&context.keep_var_on_stack); <-- This does not work on ARM devices , there is some problem
         while (context.keep_var_on_stack==1)
         {
           usleep(THREAD_SLEEP_TIME_WHILE_WAITING_FOR_NEW_CREATED_THREAD_TO_CONSUME_PARAMETERS); /*wait;*/
           fprintf(stderr,".");
         } //<- it is ok to print a little stuff here , it only happens once
      }

   //We flip the retres
   if (retres!=0) retres = 0; else retres = 1;

   //FIX (failed bind reported as a successful start) : the server thread now reports whether socket()/bind()/listen()
   //worked , previously AmmServer_Start() returned a "running" instance with nothing listening when the port was taken.
   if ( (retres) && (context.keep_var_on_stack==SERVER_THREAD_FAILED_TO_START) )
     {
       AmmServer_Error("The server thread could not bind/listen on %s:%u\n",(ip!=0)?ip:"0.0.0.0",port);
       pthread_join(instance->server_thread_id,0);
       instance->server_thread_id=0;
       instance->server_running=0;
       ServerThreads_DropRootUID(); //Never keep root privileges around , not even on the way out
       return 0;
     }

   //The HTTP socket is now bound (thread signalled us). While we still have root, bind the HTTPS socket too.
   #if USE_OPENSSL
   if (instance->sslAvailable && instance->settings.HTTPS_PORT > 0)
   {
       fprintf(stderr,"SSL: binding HTTPS socket while still root (uid=%u)\n", getuid());
       ASRV_SSL_BindHTTPSSocket(instance);
   } else {
       fprintf(stderr,"SSL: skipping HTTPS bind (sslAvailable=%d HTTPS_PORT=%d)\n",
               instance->sslAvailable, instance->settings.HTTPS_PORT);
   }
   #endif // USE_OPENSSL

   //After binding all ports ( which could require superuser powers ) , drop RootUID
   ServerThreads_DropRootUID();

  return retres;
}

int StopThreadedHTTPServer(struct AmmServer_Instance * instance)
{
  /*
     We want to stop the server that accepts new connections ( and we do that by signaling instance->stop_server=1; )
     The problem is that it will keep waiting for one more job since the server is blocked in an accept call..!
     Thats why we force the socket close which in turn terminates the server thread..
  */
  //The server thread may already be gone ( it failed to bind , or it saw GLOBAL_KILL_SERVER_SWITCH ) , either
  //way it is joined below so that nothing is torn down while it can still be running.
  if (instance->stop_server!=2)
  {
   fprintf(stderr,"Force closing bind socket... ");
   //close(instance->serversock);
   //FIX : serversock is -1 when the server thread never got a socket or already closed it on a bind/listen failure
   if (instance->serversock>=0) { shutdown(instance->serversock,SHUT_RDWR); }
   #if USE_OPENSSL
   if (instance->sslserversock >= 0) { shutdown(instance->sslserversock,SHUT_RDWR); }
   #endif // USE_OPENSSL
   instance->stop_server=1;
  }

  fprintf(stderr,"Waiting for Server to stop : ");
  fflush(stderr);
  if (instance->server_thread_id!=0)
    {
      pthread_join(instance->server_thread_id,0);
      instance->server_thread_id=0;
    }
  instance->stop_server=2;
  fprintf(stderr," .. server stopped \n");

  /*
    FIX (use of destroyed mutexes / leaked connections on shutdown) : The prespawned threads' mutexes and condition
    variables used to be destroyed BEFORE the accept-epoll thread was joined , but that thread can still be inside
    epoll_wait() for up to a second and then dispatch up to MAX_EPOLL_EVENTS_PER_WAIT accepted connections , each one
    locking a prespawned slot's mutex ( destroyed : undefined behaviour ) and possibly handing its socket to a worker
    that had already exited ( never served , never closed ). Join the epoll thread FIRST so nothing can hand out work
    anymore , then join the workers , close any socket that was handed to a worker that exited before serving it , and
    only then destroy their synchronization primitives.
  */
  if (instance->accept_epoll_fd>=0)
    {
      pthread_join(instance->accept_epoll_thread_id,0); // notices stop_server within its 1s epoll_wait timeout
      close(instance->accept_epoll_fd);
      instance->accept_epoll_fd=-1;
    }
  pendingAccept_CloseAll(instance);

  if ( (instance->prespawned_pool!=0) && (MAX_CLIENT_PRESPAWNED_THREADS>0) )
    {
      struct PreSpawnedThread * prespawned_pool = (struct PreSpawnedThread *) instance->prespawned_pool;
      unsigned int i=0;
      for (i=0; i<MAX_CLIENT_PRESPAWNED_THREADS; i++)
        {
          struct PreSpawnedThread * prespawned_data = &prespawned_pool[i];
          if (prespawned_data->thread_id!=0)
            {
              pthread_join(prespawned_data->thread_id,0);
              prespawned_data->thread_id=0;
            }
          //busy is cleared by the worker once it has served a connection , still set after the worker exited means
          //the connection was handed over but never picked up
          if (prespawned_data->busy)
            {
              close(prespawned_data->clientsock);
              prespawned_data->busy=0;
            }
          pthread_mutex_destroy(&prespawned_data->operation_mutex);
          pthread_cond_destroy(&prespawned_data->condition_var);
        }
    }

  /*
    FIX (use-after-free on shutdown) : Fresh client threads are detached and still use the instance , its cache , session
    list and client list. They used to get a fixed 2 seconds , after which AmmServer_Stop() freed all of that anyway ,
    while a client could still be inside recv()/send() for up to the socket timeouts. Since the server thread is gone
    server_running is 0 , so every keep-alive loop ends after its current request , and recv()/send() return within the
    configured socket timeouts. Wait for that long ( plus a margin ). If threads are STILL running after that ,
    AmmServer_Stop() sees AmmServer_StopLeftClientThreadsRunning() and deliberately leaks the instance instead of
    freeing memory that is still in use : a leak at shutdown is harmless , a use-after-free is not.
  */
  int longestTimeout = (varSocketTimeoutREAD_seconds>varSocketTimeoutWRITE_seconds) ? varSocketTimeoutREAD_seconds : varSocketTimeoutWRITE_seconds;
  if (longestTimeout<0) { longestTimeout=0; }
  unsigned int maxWaitIterations = (unsigned int) (longestTimeout+2) * 100; //10ms each
  unsigned int waited=0;
  while ( (AmmServer_StopLeftClientThreadsRunning(instance)) && (waited<maxWaitIterations) )
    {
      usleep(10000);
      ++waited;
    }

  if (AmmServer_StopLeftClientThreadsRunning(instance))
    {
      AmmServer_Error("%u client threads are still running after waiting %u seconds , their memory will not be freed\n",
                      __atomic_load_n(&instance->CLIENT_THREADS_STARTED,__ATOMIC_SEQ_CST)-__atomic_load_n(&instance->CLIENT_THREADS_STOPPED,__ATOMIC_SEQ_CST),
                      maxWaitIterations/100);
      return 0;
    }

  clientList_close(instance->clientList);
  instance->clientList=0;

  return (instance->stop_server==2);
}

//FIX : see StopThreadedHTTPServer() , 1 if fresh client threads that still use the instance are running
int AmmServer_StopLeftClientThreadsRunning(struct AmmServer_Instance * instance)
{
  return ( __atomic_load_n(&instance->CLIENT_THREADS_STARTED,__ATOMIC_SEQ_CST) !=
           __atomic_load_n(&instance->CLIENT_THREADS_STOPPED,__ATOMIC_SEQ_CST) );
}


unsigned int GetActiveThreadedHTTPServerThreads(struct AmmServer_Instance * instance)
{
  return getActivePrespawnedThreads(instance) + getActiveFreshThreads(instance);
}

