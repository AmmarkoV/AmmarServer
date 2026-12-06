#include "freshThreads.h"
// --------------------------------------------
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
// --------------------------------------------
#include <pthread.h>
#include <errno.h>
// --------------------------------------------
#include "../server_configuration.h"
#include "../network/networkAbstraction.h"
#include "../network/openssl_server.h"
#include "../threads/clientServer.h"
#include "../threads/threadedServer.h"
#include "../tools/logs.h"
#include "threadInitHelper.h"

#define MAX_TRIES_TO_FIND_A_THREAD_ID 5

unsigned int FindAProperThreadID(struct AmmServer_Instance * instance,int * success)
{
    *success=0;
    unsigned int starting_from = instance->CLIENT_THREADS_STARTED;
    if (starting_from>=MAX_CLIENT_THREADS) { starting_from = starting_from % MAX_CLIENT_THREADS; }

  // fprintf(stderr,"FindAProperThreadID instance pointing @ %p \n",instance);//Clear instance..!
  //  fprintf(stderr,"FindAProperThreadID thread pool pointing @ %p \n",instance->threads_pool);//Clear instance..!
    unsigned int tries=0;

    while ( tries<MAX_TRIES_TO_FIND_A_THREAD_ID )
     {
       while (starting_from<MAX_CLIENT_THREADS)
         {
            if  (  instance->threads_pool[starting_from]==0  )
                 {
                   *success=1;
                   return starting_from;
                 }
            ++starting_from;
            fprintf(stderr,"-");
          }

       starting_from=0;
       ++tries;
     }


    errorID(ASV_ERROR_COULD_NOT_FIND_A_THREADID);
    return starting_from;
}

int SingleThreadToServeNewClient(struct AmmServer_Instance * instance,int clientsock,struct sockaddr_in client,unsigned int clientlen,int is_ssl_connection)
{
    struct HTTPTransaction transaction={0};
    transaction.instance=instance;
    transaction.clientSock=clientsock;
    transaction.prespawnedThreadFlag=1; //Yes this is prespawned we dont want to end it after the client goes away

    ASRV_StartSession(instance,&transaction);

    #if USE_OPENSSL
    if (is_ssl_connection && instance->sslAvailable)
    {
        if (!ASRV_SSL_AcceptConnection(instance,&transaction,clientsock))
        {
            close(clientsock);
            ASRV_StopSession(instance,&transaction);
            return 0;
        }
    }
    #endif // USE_OPENSSL

     int i=ServeClientInternal(instance , &transaction);

    ASRV_StopSession(instance,&transaction);

    return i;
}

int SpawnThreadToServeNewClient(struct AmmServer_Instance * instance,int clientsock,struct sockaddr_in client,unsigned int clientlen,int is_ssl_connection)
{
  if (instance==0) { errorID(ASV_ERROR_INSTANCE_NOT_ALLOCATED); return 0; }
  //This Segfaults -> (inet_ntoa) fprintf(stderr,"Server Thread : Client connected: %s , %u total active threads\n", inet_ntoa(client.sin_addr),instance->CLIENT_THREADS_STARTED - instance->CLIENT_THREADS_STOPPED);

  //fprintf(stderr,"SpawnThreadToServeNewClient instance pointing @ %p \n",instance);


  if (instance->CLIENT_THREADS_STARTED - instance->CLIENT_THREADS_STOPPED >= MAX_CLIENT_THREADS)
   {
     //This needs a little thought.. it is not "nice" to drop clients  , on the other hand what`s the point on opening and
     //maintaining an idle TCP/IP connection when we are on our limits thread-wise..
     fprintf(stderr,"We are over the limit on clients served ( %u threads ) ..\nDropping client..!\n",instance->CLIENT_THREADS_STARTED - instance->CLIENT_THREADS_STOPPED); //inet_ntoa(client.sin_addr)
     return 0;
   }

  //I Have removed the lock here , so getting a thread_id is a little more complex ..
  int foundAvailiableThreadID=0;
  unsigned int threadID = FindAProperThreadID(instance,&foundAvailiableThreadID);

  if (!foundAvailiableThreadID)
  {
      errorID(ASV_ERROR_COULD_NOT_FIND_A_THREADID);
      return 0;
  }

  //TODO : Here would be a good spot to query the client socket ip address in the client_list ..
  //We may want to keep a client for opening too many connections or ban him early on , before going through the expense
  //of creating a seperate thread for him..

  // Heap-allocated so the new thread's context outlives this function's stack frame -
  // no handshake with the new thread is needed, and ServeClientAfterUnpackingThreadMessage frees it once read.
  struct PassToHTTPThread * context = (struct PassToHTTPThread *) malloc(sizeof(struct PassToHTTPThread));
  if (context==0) { errorID(ASV_ERROR_COULD_NOT_ALLOCATE_MEMORY); return 0; }
  memset((void*) context,0,sizeof(struct PassToHTTPThread));

  context->keep_var_on_stack=1;

  context->clientsock=clientsock;
  context->client=client;
  context->clientlen=clientlen;
  context->pre_spawned_thread = 0; // THIS IS A !!!NEW!!! THREAD , NOT A PRESPAWNED ONE
  context->is_ssl_connection = is_ssl_connection;
  context->thread_id =threadID;
  context->instance = instance;

  //We could only pass pointers here
  //context.webserver_root=webserver_root;
  //context.templates_root=templates_root;

  //Less Spam
  //fprintf(stderr,"Spawning a new thread %u/%u (id=%u) to serve this client , context pointing @ %p\n",instance->CLIENT_THREADS_STARTED - instance->CLIENT_THREADS_STOPPED,MAX_CLIENT_THREADS,context.thread_id,&context);

  int retres = pthread_create(&instance->threads_pool[threadID],0/*&instance->attr*/,ServeClientAfterUnpackingThreadMessage,(void*) context);
  if ( retres!=0 ) //Either code failed
     {
       errorID(ASV_ERROR_FAILED_TO_CREATE_THREAD);

       switch (retres)
       {
         case EAGAIN : warning("Insufficient resources to create another thread, or a system-imposed limit on the number of threads was encountered."); break;
         case EINVAL : warning("Invalid settings in attr."); break ;
         case EPERM  : warning("No permission to set the scheduling policy and parameters"); break ;
       };

       free(context); //No thread was created to consume and free this
     }

  if (retres!=0) { retres = 0; } else { retres = 1; }

  if (retres) { instance->CLIENT_THREADS_STARTED++; }

  return retres;
}

unsigned int getActiveFreshThreads(struct AmmServer_Instance * instance)
{
 //FIX : the subtraction was the wrong way round ( STOPPED - STARTED ) , which wrapped around to ~4 billion whenever any
 //thread was active. STOPPED is incremented atomically by the client threads , read it the same way.
 return (unsigned int) ( __atomic_load_n(&instance->CLIENT_THREADS_STARTED,__ATOMIC_SEQ_CST) -
                         __atomic_load_n(&instance->CLIENT_THREADS_STOPPED,__ATOMIC_SEQ_CST) );
}
