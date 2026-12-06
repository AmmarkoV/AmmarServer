#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include "../server_configuration.h"
#include "logs.h"
#include "directory_lists.h"
#include "http_tools.h"
#include <sys/stat.h>
#include <errno.h>
#include <time.h>
#include "../AmmServerlib.h"

//Multi line html things break code style so to keep things clean they are included as html files :)
char * starting =
 #include "../templates/include/directoryListStart.html"
;

char * ending =
 #include "../templates/include/directoryListEnd.html"
;

/*
  FIX (stored XSS / information disclosure) : GenerateDirectoryPage() used to paste file names ( dp->d_name ) and the
  client supplied path straight into <a href="..."> and the page text. A file called
  `"><script>...</script>` in any listed directory ( e.g. an upload folder ) gave stored XSS on the server's origin.
  It also opened the requested directory without checking where it really is , so directory symlinks inside the web
  root ( public_html/SHARED , svn , ... ) had the contents of directories OUTSIDE the root listed , even though
  downloading those files is refused.
  The page is now built with explicit length bookkeeping ( the old strncat()/mem_remaining arithmetic could
  underflow ) : link targets are percent-encoded , visible names are HTML-escaped , the listed directory must resolve
  inside the web root and entries that resolve outside of it ( symlinks ) are hidden.
*/
struct DirectoryListBuffer
{
  char * memory;
  unsigned long used;      //bytes written , not counting the NUL
  unsigned long allocated; //bytes allocated , always > used
};

//Append length bytes , growing the buffer as needed , returns 0 if MAX_DIRECTORY_LIST_RESPONSE_BODY would be exceeded
static int dirList_Append(struct DirectoryListBuffer * b,const char * data,unsigned long length)
{
  if (b->used+length+1>b->allocated)
  {
    unsigned long wanted = b->allocated;
    while (b->used+length+1>wanted) { wanted+=GROWSTEP_DIRECTORY_LIST_RESPONSE_BODY; }
    if (wanted>MAX_DIRECTORY_LIST_RESPONSE_BODY) { return 0; }
    char * moreMemory = (char*) realloc(b->memory,wanted);
    if (moreMemory==0) { return 0; }
    b->memory=moreMemory;
    b->allocated=wanted;
  }
  memcpy(b->memory+b->used,data,length);
  b->used+=length;
  b->memory[b->used]=0;
  return 1;
}

static int dirList_AppendString(struct DirectoryListBuffer * b,const char * data)
{
  return dirList_Append(b,data,strlen(data));
}

//Visible text : HTML-escape it
static int dirList_AppendHTMLEscaped(struct DirectoryListBuffer * b,const char * data)
{
  char escaped[(MAX_FILE_PATH*6)+1];
  AmmServer_HTMLEscape(data,escaped,sizeof(escaped));
  return dirList_AppendString(b,escaped);
}

//Link target : percent-encode everything but unreserved characters and '/' , the result is also HTML attribute safe
static int dirList_AppendURLEncodedPath(struct DirectoryListBuffer * b,const char * path)
{
  static const char hex[]="0123456789ABCDEF";
  char encoded[(MAX_FILE_PATH*3)+1];
  unsigned int o=0;
  const unsigned char * p = (const unsigned char *) path;
  while ( (*p!=0) && (o+3<sizeof(encoded)) )
  {
    if ( ((*p>='a')&&(*p<='z')) || ((*p>='A')&&(*p<='Z')) || ((*p>='0')&&(*p<='9')) ||
         (*p=='-') || (*p=='.') || (*p=='_') || (*p=='~') || (*p=='/') )
         { encoded[o++]=(char) *p; } else
         {
           encoded[o++]='%';
           encoded[o++]=hex[(*p)>>4];
           encoded[o++]=hex[(*p)&0x0F];
         }
    ++p;
  }
  encoded[o]=0;
  return dirList_AppendString(b,encoded);
}

char * GenerateDirectoryPage(const char * webserver_root,char * system_path,char * client_path,unsigned long * memoryUsed)
{
 if (!ENABLE_DIRECTORY_LISTING) { return 0; }
 fprintf(stderr,GREEN "Generating directory list page for directory %s \n" NORMAL,system_path);

 //FIX : The directory itself has to really be inside the web root , not reached through a symlink pointing elsewhere
 if (!PathResolvesWithinDirectory(webserver_root,system_path))
 {
   AmmServer_Warning("Refusing to list directory %s , it resolves outside of the web root\n",system_path);
   return 0;
 }

 struct DirectoryListBuffer b={0};
 b.allocated = INITIAL_DIRECTORY_LIST_RESPONSE_BODY+1;
 b.memory = (char*) malloc(b.allocated);
 if (b.memory==0) { errorID(ASV_ERROR_COULD_NOT_ALLOCATE_MEMORY); return 0; }
 b.memory[0]=0;

 DIR *dir = opendir(system_path);
 if (dir==0) { free(b.memory); return 0; }

 dirList_AppendString(&b,starting);

 //Every link is client_path + name , make sure there is exactly one '/' between them
 unsigned int clientPathLength = strlen(client_path);
 const char * separator = ( (clientPathLength>0) && (client_path[clientPathLength-1]=='/') ) ? "" : "/";

 int outOfMemory=0;
 struct dirent *dp=0;
 while ( (!outOfMemory) && ((dp=readdir(dir)) != 0) )
  {
    if ( (strcmp(dp->d_name,".")==0) || (strcmp(dp->d_name,"..")==0) ) { continue; }
    if (dp->d_name[0]=='.') { fprintf(stderr,YELLOW "Hidding hidden file %s from directory list\n" NORMAL,dp->d_name); continue; }

    char fullpath[(MAX_FILE_PATH*2)+2];
    if (snprintf(fullpath,sizeof(fullpath),"%s/%s",system_path,dp->d_name)>=(int) sizeof(fullpath)) { continue; }

    //FIX : hide entries ( symlinks ) that lead outside of the web root , their size/date/names are not ours to show
    if (!PathResolvesWithinDirectory(webserver_root,fullpath)) { continue; }

    char linkTarget[(MAX_FILE_PATH*2)+2];
    if (snprintf(linkTarget,sizeof(linkTarget),"%s%s%s",client_path,separator,dp->d_name)>=(int) sizeof(linkTarget)) { continue; }

    char image_file[MAX_FILE_PATH]={0};
    GetExtensionImage(dp->d_name,image_file,MAX_FILE_PATH);

    char sizeStr[64]={0};
    char dateStr[64]={0};
    struct stat st;
    if (stat(fullpath,&st)==0)
     {
       snprintf(sizeStr,sizeof(sizeStr),"%lld",(long long) st.st_size);
       //FIX : localtime() is not thread safe ( this runs on every serving thread ) and can return NULL
       struct tm modificationTime;
       if (localtime_r(&st.st_mtime,&modificationTime)!=0)
          { strftime(dateStr,sizeof(dateStr),"%Y-%m-%d %H:%M:%S",&modificationTime); }
     } else
     {
       fprintf(stderr,"Error stating file %s -> %s\n",fullpath,strerror(errno));
     }

    //Remember where this row starts so a row that does not fit can be removed again
    unsigned long rowStart = b.used;
    int ok = 1;
    ok = ok && dirList_AppendString(&b,"<tr><td><img src=\"/");
    ok = ok && dirList_AppendURLEncodedPath(&b,TemplatesInternalURI);
    ok = ok && dirList_AppendURLEncodedPath(&b,image_file);
    ok = ok && dirList_AppendString(&b,"\"></td><td><a href=\"");
    ok = ok && dirList_AppendURLEncodedPath(&b,linkTarget);
    ok = ok && dirList_AppendString(&b,"\">");
    ok = ok && dirList_AppendHTMLEscaped(&b,dp->d_name);
    ok = ok && dirList_AppendString(&b,"</a></td><td>");
    ok = ok && dirList_AppendString(&b,sizeStr);
    ok = ok && dirList_AppendString(&b,"</td><td>");
    ok = ok && dirList_AppendString(&b,dateStr);
    ok = ok && dirList_AppendString(&b,"</td></tr>\n");
    if (!ok)
    {
      b.used=rowStart;
      b.memory[b.used]=0;
      outOfMemory=1;
    }
  }
 closedir(dir);

 if (outOfMemory)
 {
   //The buffer was allocated with room to spare for this message only if the last growth succeeded , so make room
   //for it by giving up a little of the listing if we have to
   const char * limitMessage = "</table><hr><h2>Error, reached memory limit</h2></body></html>";
   unsigned long limitMessageLength = strlen(limitMessage);
   if (b.used+limitMessageLength+1>b.allocated) { b.used = (b.allocated>limitMessageLength+1) ? b.allocated-limitMessageLength-1 : 0; }
   memcpy(b.memory+b.used,limitMessage,limitMessageLength+1);
   b.used+=limitMessageLength;
   *memoryUsed=b.used;
   return b.memory;
 }

 char lastPart[1024]={0};
 snprintf(lastPart,1024,ending,TemplatesInternalURI,TemplatesInternalURI);
 if (!dirList_AppendString(&b,lastPart)) { fprintf(stderr,"Could not append the end of the directory list\n"); }

 *memoryUsed=b.used;
 return b.memory;
}
