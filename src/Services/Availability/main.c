/*
Availability , a tiny group-scheduling poll Service built on AmmarServer ( modeled on whenavailable.com )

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
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <pthread.h>
#include "../../AmmServerlib/AmmServerlib.h"

#include "state.h"
#include "poll.h"
#include "manage.h"

#define DEFAULT_BINDING_PORT 8091
#define MAX_BINDING_PORT 65534

#define DATAROOT "data/"
//FIX : data/ used to be the web root , so anyone could download every poll together with its owner token.
//The web root is now an empty directory , and the only files that leave data/ are the ones handed out below.
#define WEBSERVERROOT "www/"
char webserver_root[MAX_FILE_PATH]=WEBSERVERROOT;
char templates_root[MAX_FILE_PATH]=WEBSERVERROOT "/templates/";

struct AmmServer_RH_Context indexView={0};
struct AmmServer_RH_Context styleView={0};
struct AmmServer_RH_Context scriptView={0};
struct AmmServer_RH_Context createPollView={0};
struct AmmServer_RH_Context voteView={0};
struct AmmServer_RH_Context submitVoteView={0};
struct AmmServer_RH_Context pollResultsView={0};
struct AmmServer_RH_Context manageView={0};
struct AmmServer_RH_Context closePollView={0};
struct AmmServer_RH_Context finalizePollView={0};


/* The data directory lives next to the executable , resolving it here lets the
   service be launched from any working directory instead of only its own.. */
void resolveDataRoot()
{
  char exePath[MAX_FILE_PATH]={0};
  ssize_t exePathLength = readlink("/proc/self/exe",exePath,sizeof(exePath)-1);
  if (exePathLength<=0) { return; } //Keep the working directory relative defaults

  exePath[exePathLength]=0;
  char * lastSlash = strrchr(exePath,'/');
  if (lastSlash==0) { return; }
  *(lastSlash+1)=0;

  if (strlen(exePath)+strlen(WEBSERVERROOT "/templates/") >= MAX_DATA_ROOT) { return; }

  snprintf(dataRoot,MAX_DATA_ROOT,"%s" DATAROOT,exePath);
  snprintf(webserver_root,MAX_FILE_PATH,"%s" WEBSERVERROOT,exePath);
  snprintf(templates_root,MAX_FILE_PATH,"%s" WEBSERVERROOT "/templates/",exePath);
}


//FIX : pages are prepared by many threads at once , and nothing stopped two of them from adding a poll or a response in the
//same place , or from going past MAX_RESPONSES together
static pthread_mutex_t pollsLock = PTHREAD_MUTEX_INITIALIZER;
#define WITH_POLLS_LOCK(name,callback) \
 static void * name(struct AmmServer_DynamicRequest * rqst) \
 { \
   pthread_mutex_lock(&pollsLock); \
   void * result = callback(rqst); \
   pthread_mutex_unlock(&pollsLock); \
   return result; \
 }

WITH_POLLS_LOCK(lockedVotePage,votePage_callback)
WITH_POLLS_LOCK(lockedSubmitVote,submitVote_callback)
WITH_POLLS_LOCK(lockedCreatePoll,createPoll_callback)
WITH_POLLS_LOCK(lockedPollResults,pollResultsFragment_callback)
WITH_POLLS_LOCK(lockedManagePage,managePage_callback)
WITH_POLLS_LOCK(lockedClosePoll,closePoll_callback)
WITH_POLLS_LOCK(lockedFinalizePoll,finalizePoll_callback)


//Streams a file of data/ , the content type follows its extension
static void serveDataFile(struct AmmServer_DynamicRequest * rqst,const char * name)
{
  char path[MAX_FILE_PATH*2]={0};
  snprintf(path,sizeof(path),"%s%s",dataRoot,name);
  if (!AmmServer_DynamicRequestReturnFile(rqst,path)) { rqst->headerResponse=404; rqst->contentSize=0; }
}
static void * index_callback(struct AmmServer_DynamicRequest * rqst) { serveDataFile(rqst,"index.html"); return 0; }
static void * style_callback(struct AmmServer_DynamicRequest * rqst) { serveDataFile(rqst,"style.css"); return 0; }
static void * script_callback(struct AmmServer_DynamicRequest * rqst) { serveDataFile(rqst,"poll.js"); return 0; }


void init_dynamic_content()
{
  AmmServer_AddResourceHandler(default_server,&indexView,"/index.html",4096,0,&index_callback,DIFFERENT_PAGE_FOR_EACH_CLIENT);
  AmmServer_AddResourceHandler(default_server,&styleView,"/style.css",4096,0,&style_callback,DIFFERENT_PAGE_FOR_EACH_CLIENT);
  AmmServer_AddResourceHandler(default_server,&scriptView,"/poll.js",4096,0,&script_callback,DIFFERENT_PAGE_FOR_EACH_CLIENT);

  if ( ! loadAllPolls() ) { AmmServer_Error("Could not load polls\n"); }

  AmmServer_AddResourceHandler(default_server,&createPollView,"/createPoll.html",4096,0,&lockedCreatePoll,DIFFERENT_PAGE_FOR_EACH_CLIENT|ENABLE_RECEIVING_FILES);
  AmmServer_AddResourceHandler(default_server,&voteView,"/vote.html",300000,0,&lockedVotePage,DIFFERENT_PAGE_FOR_EACH_CLIENT);
  AmmServer_AddResourceHandler(default_server,&submitVoteView,"/submitVote.html",4096,0,&lockedSubmitVote,DIFFERENT_PAGE_FOR_EACH_CLIENT|ENABLE_RECEIVING_FILES);
  AmmServer_AddResourceHandler(default_server,&pollResultsView,"/pollResults.html",70000,0,&lockedPollResults,DIFFERENT_PAGE_FOR_EACH_CLIENT);
  AmmServer_DoNOTCacheResourceHandler(default_server,&pollResultsView);

  AmmServer_AddResourceHandler(default_server,&manageView,"/manage.html",300000,0,&lockedManagePage,DIFFERENT_PAGE_FOR_EACH_CLIENT);
  AmmServer_AddResourceHandler(default_server,&closePollView,"/closePoll.html",4096,0,&lockedClosePoll,DIFFERENT_PAGE_FOR_EACH_CLIENT|ENABLE_RECEIVING_FILES);
  AmmServer_AddResourceHandler(default_server,&finalizePollView,"/finalizePoll.html",4096,0,&lockedFinalizePoll,DIFFERENT_PAGE_FOR_EACH_CLIENT|ENABLE_RECEIVING_FILES);
}

void close_dynamic_content()
{
  unloadAllPolls();

  AmmServer_RemoveResourceHandler(default_server,&indexView,1);
  AmmServer_RemoveResourceHandler(default_server,&styleView,1);
  AmmServer_RemoveResourceHandler(default_server,&scriptView,1);
  AmmServer_RemoveResourceHandler(default_server,&createPollView,1);
  AmmServer_RemoveResourceHandler(default_server,&voteView,1);
  AmmServer_RemoveResourceHandler(default_server,&submitVoteView,1);
  AmmServer_RemoveResourceHandler(default_server,&pollResultsView,1);
  AmmServer_RemoveResourceHandler(default_server,&manageView,1);
  AmmServer_RemoveResourceHandler(default_server,&closePollView,1);
  AmmServer_RemoveResourceHandler(default_server,&finalizePollView,1);
}


int main(int argc, char *argv[])
{
    printf("\nAmmar Server %s starting up (Availability)..\n",AmmServer_Version());

    AmmServer_CheckIfHeaderBinaryAreTheSame(AMMAR_SERVER_HTTP_HEADER_SPEC);

    resolveDataRoot();

    char bindIP[MAX_IP_STRING_SIZE];
    strncpy(bindIP,"0.0.0.0",MAX_IP_STRING_SIZE);

    unsigned int port=DEFAULT_BINDING_PORT;

    mkdir(webserver_root,0755); //Already there is the normal case , not an error..
    if (!AmmServer_AddTrustedStreamDirectory(dataRoot)) { AmmServer_Error("Cannot serve files from %s\n",dataRoot); exit(1); }

    default_server = AmmServer_StartWithArgs(
                                             "availability",
                                              argc,argv,
                                              bindIP,
                                              port,
                                              0,
                                              webserver_root,
                                              templates_root
                                              );

    if (!default_server) { AmmServer_Error("Could not start server , shutting down everything.."); exit(1); }

    init_dynamic_content();

         while ( (AmmServer_Running(default_server))  )
           {
             sleep(1);
           }

    close_dynamic_content();

    AmmServer_Stop(default_server);
    AmmServer_Warning("Ammar Server stopped\n");

    return 0;
}
