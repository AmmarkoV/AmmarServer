/*
AmmarServer , main executable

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
#include "thread.h"
#include "board.h"
#include "postReceiver.h"
#include "moderation.h"

#include "../../AmmCaptcha/AmmCaptcha.h"

#define CAPTCHA_FONT_PATH "../../AmmCaptcha/font.ppm"
#define CAPTCHA_DICTIONARY_PATH "../../AmmCaptcha/ourDictionaryCaptcha.txt"
#define MAX_CAPTCHA_JPG_SIZE (10*1024) //10KB is more than enough

#define MAX_BINDING_PORT 65534

#define DEFAULT_BINDING_PORT 8080  // <--- Change this to 80 if you want to bind to the default http port..!
#define ADMIN_BINDING_PORT 8080

#define DATAROOT "data/"
//FIX : data/ used to be the web root , so anyone could download the header_N and status.ini files , with the password of every post.
//The web root is now an empty directory , and the only files that leave data/ are the ones handed out below.
#define WEBSERVERROOT "www/"
char webserver_root[MAX_FILE_PATH]=WEBSERVERROOT; // <- change this to the directory that contains your content if you dont want to use the default public_html dir..
char templates_root[MAX_FILE_PATH]=WEBSERVERROOT "/templates/";

#define MAX_SCRIPT_RESPONSE_SIZE 40960

struct AmmServer_RH_Context boardIndexView={0};
struct AmmServer_RH_Context threadIndexView={0};
struct AmmServer_RH_Context threadView={0};
struct AmmServer_RH_Context postReceiver={0};
struct AmmServer_RH_Context deletePostView={0};
struct AmmServer_RH_Context captchaView={0};
struct AmmServer_RH_Context bannerView={0};
struct AmmServer_RH_Context emptyImageView={0};
struct AmmServer_RH_Context imageView={0};


/* The data directory and the AmmCaptcha assets live at fixed places relative to the
   executable , resolving them here lets the service be launched from any working
   directory instead of only its own.. */
char captchaFontPath[MAX_FILE_PATH]=CAPTCHA_FONT_PATH;
char captchaDictionaryPath[MAX_FILE_PATH]=CAPTCHA_DICTIONARY_PATH;

void resolveDataRoot()
{
  char exePath[MAX_FILE_PATH]={0};
  ssize_t exePathLength = readlink("/proc/self/exe",exePath,sizeof(exePath)-1);
  if (exePathLength<=0) { return; } //Keep the working directory relative defaults

  exePath[exePathLength]=0;
  char * lastSlash = strrchr(exePath,'/');
  if (lastSlash==0) { return; }
  *(lastSlash+1)=0;

  if (strlen(exePath)+strlen(CAPTCHA_DICTIONARY_PATH) >= MAX_DATA_ROOT) { return; }

  snprintf(dataRoot,MAX_DATA_ROOT,"%s" DATAROOT,exePath);
  snprintf(webserver_root,MAX_FILE_PATH,"%s" WEBSERVERROOT,exePath);
  snprintf(templates_root,MAX_FILE_PATH,"%s" WEBSERVERROOT "/templates/",exePath);
  snprintf(captchaFontPath,MAX_FILE_PATH,"%s" CAPTCHA_FONT_PATH,exePath);
  snprintf(captchaDictionaryPath,MAX_FILE_PATH,"%s" CAPTCHA_DICTIONARY_PATH,exePath);
}


//Serves the JPEG image for a captcha , the same way MyURL's serve_captcha_page does
void * serve_captcha_page(struct AmmServer_DynamicRequest * rqst)
{
  char captchaIDStr[32]={0};
  _GETcpy(rqst,"id",captchaIDStr,sizeof(captchaIDStr));
  unsigned int captchaID = (unsigned int) atoi(captchaIDStr);

  //The encoder needs the REAL capacity of rqst->content : the server hands the callback a contentSize
  //of 0 ( capacity lives in MAXcontentSize ) , and BasicImaging's strict memory API rightly rejects 0.
  rqst->contentSize=rqst->MAXcontentSize;
  if (!AmmCaptcha_getCaptchaFrame(captchaID,rqst->content,&rqst->contentSize))
   { rqst->contentSize=0; } //FIX : on failure contentSize stayed at MAXcontentSize and the whole buffer was sent as it was
  return 0;
}


//FIX : pages are prepared by many threads at once , and nothing stopped a reply from being deleted ( and its text freed )
//while another client's page was being made out of it , or two new posts from taking the same place in a thread.
static pthread_mutex_t siteLock = PTHREAD_MUTEX_INITIALIZER;
#define WITH_SITE_LOCK(name,callback) \
 static void * name(struct AmmServer_DynamicRequest * rqst) \
 { \
   pthread_mutex_lock(&siteLock); \
   void * result = callback(rqst); \
   pthread_mutex_unlock(&siteLock); \
   return result; \
 }

WITH_SITE_LOCK(lockedThreadIndexView,prepareThreadIndexView)
WITH_SITE_LOCK(lockedThreadView,prepareThreadView)
WITH_SITE_LOCK(lockedPostReceiver,processPostReceiver)
WITH_SITE_LOCK(lockedDeletePost,processDeletePost)


//Streams a file of data/ , the content type follows its extension
static void serveDataFile(struct AmmServer_DynamicRequest * rqst,const char * name)
{
  char path[MAX_FILE_PATH*2]={0};
  snprintf(path,sizeof(path),"%s%s",dataRoot,name);
  if (!AmmServer_DynamicRequestReturnFile(rqst,path)) { rqst->headerResponse=404; rqst->contentSize=0; }
}
static void * banner_callback(struct AmmServer_DynamicRequest * rqst) { serveDataFile(rqst,"banner.jpg"); return 0; }
static void * emptyImage_callback(struct AmmServer_DynamicRequest * rqst) { serveDataFile(rqst,"empty.png"); return 0; }

//image.html?board=b&thread=000000001&file=image_0.jpg , only the images of a thread and nothing else that is stored next to them
static void * image_callback(struct AmmServer_DynamicRequest * rqst)
{
  char board[MAX_STRING_SIZE]={0};
  char thread[MAX_STRING_SIZE]={0};
  char file[MAX_STRING_SIZE]={0};
  if ( (!_GETcpy(rqst,"board",board,sizeof(board))) || (!_GETcpy(rqst,"thread",thread,sizeof(thread))) || (!_GETcpy(rqst,"file",file,sizeof(file))) ||
       (strchr(board,'/')!=0) || (strchr(thread,'/')!=0) || (strchr(file,'/')!=0) || (board[0]=='.') || (thread[0]=='.') ||
       ( (strncmp(file,"image_",6)!=0) && (strncmp(file,"thumb_",6)!=0) ) )
   { rqst->headerResponse=404; rqst->contentSize=0; return 0; }

  char name[MAX_STRING_SIZE*3+16]={0};
  snprintf(name,sizeof(name),"board/%s/%s/%s",board,thread,file);
  serveDataFile(rqst,name);
  return 0;
}


//This function adds a Resource Handler for the pages stats.html and formtest.html and associates stats , form and their callback functions
void init_dynamic_content()
{
  AmmServer_AddResourceHandler(default_server,&boardIndexView,"/index.html",4096,0,&prepareBoardIndexView,SAME_PAGE_FOR_ALL_CLIENTS);
  //threadIndexView/threadView embed a per-session CSRF token ( AmmServer_GenerateCSRFToken ) , so they can no
  //longer be one buffer shared/cached across every visitor - each client needs its own copy with its own token
  //baked in ( same switch MyURL's create_url made ). useSessionLifecycle issues/reads the session cookie that
  //the token is bound to ; postReceiver needs it too so AmmServer_ValidateCSRFToken can read that same session.
  AmmServer_AddResourceHandler(default_server,&threadIndexView,"/threadIndexView.html",46096,0,&lockedThreadIndexView,DIFFERENT_PAGE_FOR_EACH_CLIENT);
  AmmServer_AddResourceHandler(default_server,&threadView,"/threadView.html",46096,0,&lockedThreadView,DIFFERENT_PAGE_FOR_EACH_CLIENT);
  AmmServer_AddResourceHandler(default_server,&postReceiver,"/postReceiver.html",4096,0,&lockedPostReceiver,DIFFERENT_PAGE_FOR_EACH_CLIENT|ENABLE_RECEIVING_FILES);
  AmmServer_AddResourceHandler(default_server,&deletePostView,"/deletePost.html",4096,0,&lockedDeletePost,DIFFERENT_PAGE_FOR_EACH_CLIENT);
  threadIndexView.requestContext.useSessionLifecycle=1;
  threadView.requestContext.useSessionLifecycle=1;
  postReceiver.requestContext.useSessionLifecycle=1;

  AmmServer_AddResourceHandler(default_server,&bannerView,"/banner.jpg",4096,0,&banner_callback,DIFFERENT_PAGE_FOR_EACH_CLIENT);
  AmmServer_AddResourceHandler(default_server,&emptyImageView,"/empty.png",4096,0,&emptyImage_callback,DIFFERENT_PAGE_FOR_EACH_CLIENT);
  AmmServer_AddResourceHandler(default_server,&imageView,"/image.html",4096,0,&image_callback,DIFFERENT_PAGE_FOR_EACH_CLIENT);
  AmmServer_AddResourceHandler(default_server,&captchaView,"/captcha.jpg",MAX_CAPTCHA_JPG_SIZE,0,&serve_captcha_page,DIFFERENT_PAGE_FOR_EACH_CLIENT);
  AmmServer_DoNOTCacheResourceHandler(default_server,&captchaView);

  if ( !AmmCaptcha_initialize(captchaFontPath,captchaDictionaryPath) )
  {
    AmmServer_Error("Could not initialize AmmCaptcha , posting will not be spam protected\n");
  }

  char settingsPath[MAX_FILE_PATH]={0};
  snprintf(settingsPath,sizeof(settingsPath),"%ssettings.ini",dataRoot);
  loadSite(settingsPath);
}

//This function destroys all Resource Handlers and free's all allocated memory..!
void close_dynamic_content()
{
    unloadSite();

    AmmCaptcha_destroy();

    AmmServer_RemoveResourceHandler(default_server,&boardIndexView,1);
    AmmServer_RemoveResourceHandler(default_server,&threadIndexView,1);
    AmmServer_RemoveResourceHandler(default_server,&threadView,1);
    AmmServer_RemoveResourceHandler(default_server,&postReceiver,1);
    AmmServer_RemoveResourceHandler(default_server,&deletePostView,1);
    AmmServer_RemoveResourceHandler(default_server,&captchaView,1);
    AmmServer_RemoveResourceHandler(default_server,&bannerView,1);
    AmmServer_RemoveResourceHandler(default_server,&emptyImageView,1);
    AmmServer_RemoveResourceHandler(default_server,&imageView,1);

}




int main(int argc, char *argv[])
{
    printf("\nAmmar Server %s starting up..\n",AmmServer_Version());
   //If we have a command line arguments we overwrite our buffers

    //Check binary and header spec
    AmmServer_CheckIfHeaderBinaryAreTheSame(AMMAR_SERVER_HTTP_HEADER_SPEC);

    resolveDataRoot();
    //Register termination signal for when we receive SIGKILL etc
    //AmmServer_RegisterTerminationSignal(&close_dynamic_content);

    char bindIP[MAX_IP_STRING_SIZE];
    strncpy(bindIP,"0.0.0.0",MAX_IP_STRING_SIZE);

    unsigned int port=DEFAULT_BINDING_PORT;


    mkdir(webserver_root,0755); //Already there is the normal case , not an error..
    if (!AmmServer_AddTrustedStreamDirectory(dataRoot)) { AmmServer_Error("Cannot serve files from %s\n",dataRoot); exit(1); }

    default_server = AmmServer_StartWithArgs(
                                             "habchan",
                                              argc,argv , //The internal server will use the arguments to change settings
                                              //If you don't want this look at the AmmServer_Start call
                                              bindIP,
                                              port,
                                              0, /*This means we don't want a specific configuration file*/
                                              webserver_root,
                                              templates_root
                                              );

    if (!default_server) { AmmServer_Error("Could not start server , shutting down everything.."); exit(1); }

    //Create dynamic content allocations and associate context to the correct files
    init_dynamic_content();
    //stats.html and formtest.html should be availiable from now on..!


         while ( (AmmServer_Running(default_server))  )
           {
             //Main thread should just sleep and let the background threads do the hard work..!
             //In other applications the programmer could use the main thread to do anything he likes..
             //The only caveat is that he would takeup more CPU time from the server and that he would have to poll
             //the AmmServer_Running() call once in a while to make sure everything is in order
             //usleep(60000);
             sleep(1);
           }


    //Delete dynamic content allocations and remove stats.html and formtest.html from the server
    close_dynamic_content();

    //Stop the server and clean state
    AmmServer_Stop(default_server);
    AmmServer_Warning("Ammar Server stopped\n");

    return 0;
}
