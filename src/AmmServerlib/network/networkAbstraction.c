#include "networkAbstraction.h"
#include "openssl_server.h"
#include "../server_configuration.h"
#include "../tools/time_provider.h"
// --------------------------------------------
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
// --------------------------------------------
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/uio.h>
// --------------------------------------------
#if USE_OPENSSL
 #include <openssl/ssl.h>
 #include <openssl/err.h>
#endif // USE_OPENSSL
// --------------------------------------------


int ASRV_StartSession(
                      struct AmmServer_Instance * instance,
                      struct HTTPTransaction * transaction
                     )
{
  #if USE_OPENSSL
   transaction->ssl = NULL;
  #endif
  return 0;
}

int ASRV_StopSession(
                      struct AmmServer_Instance * instance,
                      struct HTTPTransaction * transaction
                     )
{
  #if USE_OPENSSL
   ASRV_SSL_ShutdownConnection(transaction);
  #endif
  return 0;
}


/*
  FIX (truncated responses / keep-alive desync) : This used to issue a single send() / SSL_write() and callers
  treated any positive return value as "everything was sent". Client sockets have SO_SNDTIMEO set
  ( see setSocketTimeouts() ) , so a blocking send() to a slow reader can legitimately return a SHORT count , and
  any signal can interrupt it. The client then received fewer bytes than the Content-Length we announced , and on a
  keep-alive connection the next response was read as the remainder of this one. Callers also passed MSG_WAITALL ,
  which is a recv() flag and does nothing for send().
  ASRV_Send() now keeps sending until the whole buffer is out. It returns len ( clamped to INT_MAX ) on success , and
  -1 if the connection failed or timed out part way , so no caller can mistake a partial write for success.
*/
int ASRV_Send(
              struct AmmServer_Instance * instance,
              struct HTTPTransaction * transaction,
              const void *buf,
              size_t len,
              int flags
              )
{
  const char * cursor = (const char *) buf;
  size_t remaining = len;
  flags &= ~MSG_WAITALL; //Meaningless for send()

  while (remaining>0)
  {
    ssize_t opres;
    #if USE_OPENSSL
    if (transaction->ssl != NULL)
      {
        int chunk = (remaining>(size_t) INT_MAX) ? INT_MAX : (int) remaining;
        ERR_clear_error();
        opres = SSL_write(transaction->ssl, cursor, chunk);
        if (opres<=0)
          {
            if (ASRV_SSL_WaitForSocket(transaction,transaction->ssl,(int) opres,varSocketTimeoutWRITE_seconds,0,0)) { continue; }
            return -1;
          }
      } else
    #endif // USE_OPENSSL
      {
        opres = send(transaction->clientSock, cursor, remaining, flags);
        if (opres<0)
          {
            if (errno==EINTR) { continue; } //Interrupted before anything was sent , just retry
            return -1; //Includes EAGAIN/EWOULDBLOCK , i.e. SO_SNDTIMEO expired with the client not reading
          }
        if (opres==0) { return -1; } //Should not happen for a non zero length on a stream socket , do not spin
      }

    instance->statistics.totalUploadKB+=(unsigned long) opres/1024;
    instance->statistics.totalUploadBytes+=(unsigned long)opres;
    transaction->bytesSent+=(unsigned long)opres;

    cursor    += opres;
    remaining -= (size_t) opres;
  }

  return (len>(size_t) INT_MAX) ? INT_MAX : (int) len;
}


ssize_t ASRV_Recv(
                  struct AmmServer_Instance * instance,
                  struct HTTPTransaction * transaction,
                  void *buf, size_t len, int flags)
{
  ssize_t opres;
  #if USE_OPENSSL
  if (transaction->ssl != NULL)
    {
      //Looks like recv() with SO_RCVTIMEO to the caller. The deadline is for a TLS record that arrives a byte at a time ,
      //SSL_read() has nothing to return until all of it is here
      unsigned long deadlineMS = (varSocketTimeoutREAD_seconds>0) ?
                                  GetTickCountAmmServ()+(unsigned long) varSocketTimeoutREAD_seconds*REQUEST_DEADLINE_IN_READ_TIMEOUTS*1000 : 0;
      int timedOut=0;
      do
      {
        ERR_clear_error();
        opres = SSL_read(transaction->ssl, buf, (int)len);
      } while ( (opres<=0) && (ASRV_SSL_WaitForSocket(transaction,transaction->ssl,(int) opres,varSocketTimeoutREAD_seconds,deadlineMS,&timedOut)) );

      if (timedOut) { opres=-1; errno=EWOULDBLOCK; } else
      if ( (opres<0) && (errno==EWOULDBLOCK) ) { errno=ECONNRESET; } //errno is a leftover of the last wait , the connection failed
    } else
  #endif // USE_OPENSSL
    {
      opres = recv(transaction->clientSock, buf, len, flags);
    }

  if (opres>0)
       {
         instance->statistics.totalDownloadKB+=(unsigned long) opres/1024;
         instance->statistics.totalDownloadBytes+=(unsigned long)opres;
       }
  return opres;
}
