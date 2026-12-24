#include "openssl_server.h"

#if USE_OPENSSL
// --------------------------------------------
#include <stdio.h>
#include <unistd.h>
#include <stdint.h>
#include <fcntl.h>
#include <poll.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include "../server_configuration.h"
#include "../security/banlist.h"
#include "../tools/time_provider.h"
// --------------------------------------------

int ASRV_SSL_InitContext(struct AmmServer_Instance * instance)
{
    if (!instance) { return 0; }

    OPENSSL_init_ssl(0, NULL);

    SSL_CTX * ctx = SSL_CTX_new(TLS_server_method());
    if (!ctx)
    {
        fprintf(stderr, "ASRV_SSL_InitContext: SSL_CTX_new failed\n");
        ERR_print_errors_fp(stderr);
        return 0;
    }

    SSL_CTX_set_options(ctx, SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 | SSL_OP_SINGLE_DH_USE);

    if (!instance->settings.SSL_CERT_PATH || !instance->settings.SSL_KEY_PATH)
    {
        fprintf(stderr, "ASRV_SSL_InitContext: SSL_CERT_PATH or SSL_KEY_PATH not set\n");
        SSL_CTX_free(ctx);
        return 0;
    }

    if (SSL_CTX_use_certificate_file(ctx, instance->settings.SSL_CERT_PATH, SSL_FILETYPE_PEM) <= 0)
    {
        fprintf(stderr, "ASRV_SSL_InitContext: failed to load certificate %s\n", instance->settings.SSL_CERT_PATH);
        ERR_print_errors_fp(stderr);
        SSL_CTX_free(ctx);
        return 0;
    }

    if (SSL_CTX_use_PrivateKey_file(ctx, instance->settings.SSL_KEY_PATH, SSL_FILETYPE_PEM) <= 0)
    {
        fprintf(stderr, "ASRV_SSL_InitContext: failed to load private key %s\n", instance->settings.SSL_KEY_PATH);
        ERR_print_errors_fp(stderr);
        SSL_CTX_free(ctx);
        return 0;
    }

    if (!SSL_CTX_check_private_key(ctx))
    {
        fprintf(stderr, "ASRV_SSL_InitContext: certificate and private key do not match\n");
        ERR_print_errors_fp(stderr);
        SSL_CTX_free(ctx);
        return 0;
    }

    instance->sslctx = ctx;
    instance->sslAvailable = 1;
    fprintf(stderr, "ASRV_SSL_InitContext: TLS context ready (cert=%s)\n", instance->settings.SSL_CERT_PATH);
    return 1;
}


/*
  FIX (remote DoS) : The TLS handshake used to run before any socket timeout was set , so a client that connected to the HTTPS
  port and sent nothing held its thread forever ( MAX_CLIENT_THREADS of them and nobody else is served ). SO_RCVTIMEO alone
  would not be enough : OpenSSL keeps calling recv() until it has a whole TLS record , so one byte every few seconds restarts
  it without us ever getting control back. TLS sockets are therefore non-blocking and all the waiting happens here , where it
  can be measured.
*/
int ASRV_SSL_WaitForSocket(struct HTTPTransaction * transaction,SSL * ssl,int sslResult,int idleSeconds,unsigned long deadlineMS,int * timedOut)
{
    if (timedOut!=0) { *timedOut=0; }

    struct pollfd waitFor;
    memset(&waitFor,0,sizeof(waitFor));
    waitFor.fd = transaction->clientSock;
    switch (SSL_get_error(ssl,sslResult))
    {
        case SSL_ERROR_WANT_READ  : waitFor.events=POLLIN;  break;
        case SSL_ERROR_WANT_WRITE : waitFor.events=POLLOUT; break;
        default : return 0;
    }

    unsigned long now = GetTickCountAmmServ();
    unsigned long until = (idleSeconds>0) ? now+(unsigned long) idleSeconds*1000 : 0; //0 = configured to wait forever
    if ( (deadlineMS!=0) && ( (until==0) || (deadlineMS<until) ) ) { until=deadlineMS; }

    for (;;)
    {
        int waitMS=-1;
        if (until!=0)
        {
            if (now>=until) { if (timedOut!=0) { *timedOut=1; } return 0; }
            waitMS=(int) (until-now);
        }
        int ready=poll(&waitFor,1,waitMS);
        if (ready>0) { return 1; }
        if ( (ready<0) && (errno!=EINTR) ) { return 0; }
        now=GetTickCountAmmServ();
    }
}


int ASRV_SSL_AcceptConnection(struct AmmServer_Instance * instance,
                               struct HTTPTransaction    * transaction,
                               int                        clientsock)
{
    #if DEBUG_MESSAGES
    fprintf(stderr, "ASRV_SSL_AcceptConnection: called (fd=%d sslctx=%p)\n",
            clientsock, instance ? (void*)instance->sslctx : NULL);
    #endif // DEBUG_MESSAGES

    if (!instance)          { fprintf(stderr, "ASRV_SSL_AcceptConnection: null instance\n"); return 0; }
    if (!transaction)       { fprintf(stderr, "ASRV_SSL_AcceptConnection: null transaction\n"); return 0; }
    if (!instance->sslctx)  { fprintf(stderr, "ASRV_SSL_AcceptConnection: sslctx is NULL\n"); return 0; }

    SSL * ssl = SSL_new(instance->sslctx);
    if (!ssl)
    {
        fprintf(stderr, "ASRV_SSL_AcceptConnection: SSL_new failed\n");
        ERR_print_errors_fp(stderr);
        return 0;
    }

    SSL_set_fd(ssl, clientsock);
    #if DEBUG_MESSAGES
    fprintf(stderr, "ASRV_SSL_AcceptConnection: starting SSL_accept on fd=%d\n", clientsock);
    #endif // DEBUG_MESSAGES

    int socketFlags = fcntl(clientsock,F_GETFL,0);
    if ( (socketFlags<0) || (fcntl(clientsock,F_SETFL,socketFlags|O_NONBLOCK)<0) )
    {
        perror("ASRV_SSL_AcceptConnection: fcntl()");
        SSL_free(ssl);
        return 0;
    }

    unsigned long deadlineMS = (varSocketTimeoutREAD_seconds>0) ?
                                GetTickCountAmmServ()+(unsigned long) varSocketTimeoutREAD_seconds*REQUEST_DEADLINE_IN_READ_TIMEOUTS*1000 : 0;
    int timedOut=0;
    int ret=0;
    do
    {
        ERR_clear_error(); //SSL_get_error() and the check below also look at what an earlier connection left in this thread's queue
        ret = SSL_accept(ssl);
    } while ( (ret<=0) && (ASRV_SSL_WaitForSocket(transaction,ssl,ret,varSocketTimeoutREAD_seconds,deadlineMS,&timedOut)) );

    if (timedOut)
    {   //Not a strike , a phone that lost its signal looks the same
        fprintf(stderr, "ASRV_SSL_AcceptConnection: handshake timed out from %s\n", transaction->ipStr);
        SSL_free(ssl);
        return 0;
    }

    if (ret <= 0)
    {
        int err = SSL_get_error(ssl, ret);
        //A client that sent us a TLS alert chose to hang up , e.g. a browser refusing a self-signed certificate ,
        //that is never held against it. Any other failure ( no shared cipher , unsupported protocol , plain HTTP on
        //the HTTPS port , hanging up mid handshake .. ) is what scanners do , so it counts as a strike for the IP
        int peerSentAlert = ( ERR_GET_REASON(ERR_peek_error()) >= SSL_AD_REASON_OFFSET );
        fprintf(stderr, "ASRV_SSL_AcceptConnection: SSL_accept failed (SSL_get_error=%d) from %s\n", err, transaction->ipStr);
        ERR_print_errors_fp(stderr);
        if (!peerSentAlert) { banlist_signalBadBehaviour(transaction->ipStr); }
        SSL_free(ssl);
        return 0;
    }

    #if DEBUG_MESSAGES
    fprintf(stderr, "ASRV_SSL_AcceptConnection: TLS handshake complete (cipher=%s)\n",
            SSL_get_cipher(ssl));
    #endif // DEBUG_MESSAGES
    transaction->ssl = ssl;
    return 1;
}


void ASRV_SSL_ShutdownConnection(struct HTTPTransaction * transaction)
{
    if (!transaction || !transaction->ssl) { return; }
    /* Send close_notify; do not wait for peer reply to avoid hanging on broken clients. */
    SSL_shutdown(transaction->ssl);
    SSL_free(transaction->ssl);
    transaction->ssl = NULL;
}


int ASRV_SSL_BindHTTPSSocket(struct AmmServer_Instance * instance)
{
    fprintf(stderr, "ASRV_SSL_BindHTTPSSocket: called (instance=%p sslAvailable=%d sslserversock=%d HTTPS_PORT=%d)\n",
            (void*)instance,
            instance ? instance->sslAvailable : -1,
            instance ? instance->sslserversock : -1,
            instance ? instance->settings.HTTPS_PORT : 0);

    if (!instance)              { fprintf(stderr, "ASRV_SSL_BindHTTPSSocket: null instance\n"); return 0; }
    if (!instance->sslAvailable){ fprintf(stderr, "ASRV_SSL_BindHTTPSSocket: sslAvailable=0, SSL context not ready\n"); return 0; }
    if (instance->settings.HTTPS_PORT <= 0) { fprintf(stderr, "ASRV_SSL_BindHTTPSSocket: HTTPS_PORT not set\n"); return 0; }
    if (instance->sslserversock >= 0) { fprintf(stderr, "ASRV_SSL_BindHTTPSSocket: already bound (fd=%d)\n", instance->sslserversock); return 1; }

    int sslsock = socket(AF_INET, SOCK_STREAM, 0);
    if (sslsock < 0)
    {
        perror("ASRV_SSL_BindHTTPSSocket: socket()");
        return 0;
    }
    fprintf(stderr, "ASRV_SSL_BindHTTPSSocket: socket fd=%d\n", sslsock);

    int sslsock_flags = fcntl(sslsock,F_GETFL,0);
    fcntl(sslsock,F_SETFL,sslsock_flags|O_NONBLOCK);

    int yes = 1;
    setsockopt(sslsock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(int));
    setsockopt(sslsock, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(int));

    struct sockaddr_in ssl_server;
    memset(&ssl_server, 0, sizeof(ssl_server));
    ssl_server.sin_family      = AF_INET;
    ssl_server.sin_port        = htons((uint16_t)instance->settings.HTTPS_PORT);
    ssl_server.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(sslsock, (struct sockaddr *)&ssl_server, sizeof(ssl_server)) < 0)
    {
        perror("ASRV_SSL_BindHTTPSSocket: bind()");
        fprintf(stderr, "ASRV_SSL_BindHTTPSSocket: bind() failed on port %d\n", instance->settings.HTTPS_PORT);
        close(sslsock);
        return 0;
    }
    fprintf(stderr, "ASRV_SSL_BindHTTPSSocket: bind() ok on port %d\n", instance->settings.HTTPS_PORT);

    if (listen(sslsock, 128) < 0)
    {
        perror("ASRV_SSL_BindHTTPSSocket: listen()");
        close(sslsock);
        return 0;
    }

    instance->sslserversock = sslsock;
    fprintf(stderr, "ASRV_SSL_BindHTTPSSocket: HTTPS socket ready fd=%d port=%d\n", sslsock, instance->settings.HTTPS_PORT);
    return 1;
}


void ASRV_SSL_DestroyContext(struct AmmServer_Instance * instance)
{
    if (!instance || !instance->sslctx) { return; }
    SSL_CTX_free(instance->sslctx);
    instance->sslctx    = NULL;
    instance->sslAvailable = 0;
}

#endif // USE_OPENSSL
