
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

#include <sys/types.h>
#include <dirent.h>

#include "../../AmmServerlib/AmmServerlib.h"
#include "../../AmmServerlib/stringscanners/imageFiles.h"
#include "../../Hashmap/hashmap.h"
#include "../../InputParser/InputParser_C.h"
#include "../../BasicImaging/basicImaging.h"


#include "state.h"
#include "board.h"
#include "thread.h"
#include "post.h"


struct AmmServer_Instance  * default_server=0;
struct AmmServer_Instance  * admin_server=0;
struct AmmServer_RequestOverride_Context GET_override={{0}};

struct hashMap * boardHashMap =0;
struct hashMap * threadHashMap =0;

struct site ourSite={0};
char dataRoot[MAX_DATA_ROOT]="data/";

struct AmmServer_MemoryHandler * threadIndexPage = 0;




int loadSite( char * filename )
{
  boardHashMap = hashMap_Create( 100 , 100 , 0 , 1 /*We should have sorting enabled..!*/ );
  threadHashMap = hashMap_Create( 10000 , 1000 , 0 , 1 /*We should have sorting enabled..!*/ );

    unsigned int numberOfElements=0;
    char what2GetBack[1024]={0};
    char countBoardsCommand[MAX_FILE_PATH]={0};
    snprintf(countBoardsCommand,sizeof(countBoardsCommand),"ls '%sboard' -al | cut -d ' ' -f10 | wc -l ",dataRoot);
    AmmServer_ExecuteCommandLine(countBoardsCommand, what2GetBack , 1024 );
    numberOfElements = atoi(what2GetBack);

    ourSite.boards = (struct board * ) calloc(MAX_BOARDS,sizeof(struct board)); //addBoardToSite() checks threads==0
    if (ourSite.boards == 0 ) { fprintf(stderr,"Cannot allocate memory to hold boards , failed to load "); return 0; }

    ourSite.maxNumberOfBoards = MAX_BOARDS;
    ourSite.numberOfBoards = 0;
    strncpy(ourSite.siteName ,filename  ,MAX_STRING_SIZE  );


    char indexTemplate[MAX_FILE_PATH]={0};
    snprintf(indexTemplate,sizeof(indexTemplate),"%ssimple.html",dataRoot);
    threadIndexPage      = AmmServer_ReadFileToMemoryHandler(indexTemplate);

   //------------------------------------------------------

   char line [LINE_MAX_LENGTH]={0};
   //Try and open filename , this is an optional configuration file so its absence should not stop boards from loading
   FILE * fp = fopen(filename,"r");
   if (fp == 0 )
   {
     fprintf(stderr,"Cannot open %s , continuing with default site settings \n",filename);
   } else
   {
    //Allocate a token parser
    struct InputParserC * ipc=0;
    ipc = InputParser_Create(LINE_MAX_LENGTH,5);
    if (ipc==0) { fprintf(stderr,"Cannot allocate memory for new stream\n"); fclose(fp); return 0; }

    while (!feof(fp))
       {
         //We get a new line out of the file
         unsigned int readOpResult = (fgets(line,LINE_MAX_LENGTH,fp)!=0);
         if ( readOpResult != 0 )
           {
             //We tokenize it
             unsigned int words_count = InputParser_SeperateWords(ipc,line,0);
             if ( words_count > 0 )
              {
                if (InputParser_WordCompareNoCase(ipc,0,(char*)"SITENAME",8)==1)
                {
                     InputParser_GetWord(ipc,1, ourSite.siteName , MAX_STRING_SIZE );
                } else
                if (InputParser_WordCompareNoCase(ipc,0,(char*)"SITEDESCRIPTION",8)==1)
                {
                     InputParser_GetWord(ipc,1, ourSite.siteDescription , MAX_STRING_SIZE );
                }
              }
          }
       }

    InputParser_Destroy(ipc);
    fclose(fp);
   }




   DIR *dp;
   struct dirent *ep;
   char boardsDir[MAX_FILE_PATH]={0};
   snprintf(boardsDir,sizeof(boardsDir),"%sboard",dataRoot);

   dp = opendir (boardsDir);
   if (dp != NULL)
    {
      while (ep = readdir (dp))
       {
         if (strcmp(ep->d_name,".")==0)  { } else
         if (strcmp(ep->d_name,"..")==0) { } else
            {
              //fprintf(stderr,"Adding board %s \n",ep->d_name);
              addBoardToSite( &ourSite , ep->d_name );
            }
       }
      closedir (dp);
    } else
    {
     fprintf(stderr,"Cannot open directory to list channels \n");
    }



  return 1;
}

int unloadSite()
{

  hashMap_Destroy( boardHashMap );
  hashMap_Destroy( threadHashMap );

  free(threadIndexPage);
  return 1;
}




//FIX : every board numbers its threads from 000000001 , but they were stored by that name alone , so of all the threads
//sharing a number on different boards only one could be opened. The key is now board/thread ( neither can contain a / ).
int addThreadToHashMap( const char * boardName , const char * threadName , unsigned long encodedThread )
{
  char key[MAX_STRING_SIZE*2]={0};
  snprintf(key,sizeof(key),"%s/%s",boardName,threadName);
  return hashMap_AddULong(threadHashMap,key,encodedThread);
}

int findThreadInHashMap( const char * boardName , const char * threadName , unsigned long * encodedThread )
{
  char key[MAX_STRING_SIZE*2]={0};
  snprintf(key,sizeof(key),"%s/%s",boardName,threadName);
  return hashMap_GetULongPayload(threadHashMap,key,encodedThread);
}


void fillTimestampNow( struct timestamp * t )
{
  if (t==0) { return; }
  time_t now = time(0);
  //FIX : localtime/gmtime return a pointer to one static struct tm shared by every thread , another client thread converting a time between this call and the reads below overwrote it ; the _r version fills a struct of our own.
  struct tm ltStorage={0};
  struct tm * lt = localtime_r(&now,&ltStorage);
  if (lt==0) { lt=&ltStorage; } //An unrepresentable time leaves the zeroed struct
  t->year   = lt->tm_year+1900;
  t->month  = lt->tm_mon+1;
  t->day    = lt->tm_mday;
  t->hour   = lt->tm_hour;
  t->minute = lt->tm_min;
  t->second = lt->tm_sec;
}


//Determines the REAL type of an uploaded file by sniffing its magic bytes , rather than trusting the extension
//on the filename the browser sent us ( which is trivial to fake , e.g. naming an arbitrary file "x.jpg" ).
//Only files that are genuinely one of these 3 formats are ever accepted for storage.
int detectImageType(const char * bytes , unsigned int size , char * outExt , unsigned int outExtSize)
{
  if ( (bytes==0) || (outExt==0) ) { return 0; }

  if ( (size>=3) && ((unsigned char)bytes[0]==0xFF) && ((unsigned char)bytes[1]==0xD8) && ((unsigned char)bytes[2]==0xFF) )
  {
    snprintf(outExt,outExtSize,"jpg");
    return 1;
  }

  if ( (size>=8) && (memcmp(bytes,"\x89\x50\x4E\x47\x0D\x0A\x1A\x0A",8)==0) )
  {
    snprintf(outExt,outExtSize,"png");
    return 1;
  }

  if ( (size>=6) && ( (memcmp(bytes,"GIF87a",6)==0) || (memcmp(bytes,"GIF89a",6)==0) ) )
  {
    snprintf(outExt,outExtSize,"gif");
    return 1;
  }

  return 0;
}


//Thumbnails live right next to the full image , named the same way just with the "image_" prefix swapped for
//"thumb_" , so no extra bookkeeping ( or header_N field ) is needed to know a thumbnail's name from the full one.
void deriveThumbnailName( const char * cachedImageName , char * outThumbName , unsigned int outThumbNameSize )
{
  const char * rest = cachedImageName;
  if ( (cachedImageName!=0) && (strncmp(cachedImageName,"image_",6)==0) ) { rest = cachedImageName+6; }
  snprintf(outThumbName,outThumbNameSize,"thumb_%s",(rest!=0)?rest:"");
}


//Best effort thumbnail generation ( no more shelling out to ImageMagick `convert` ) . The old
//best-effort contract is preserved : on ANY failure - unreadable source , undecodable format ( GIFs
//have no codec here ) , out of memory - BasicImaging_ThumbnailFile() falls back to copying the
//source verbatim to thumbPath , so thread.c always has a usable thumb_* to serve ( for GIFs that
//means the full-size file , accepted ). Returns 1 = a real resized thumbnail , 0 = verbatim copy.
static int generateThumbnail(const char * sourcePath , const char * thumbPath)
{
  return BasicImaging_ThumbnailFile(sourcePath,thumbPath,200,82);
}


//Fallback used only by loadPostHeader() for header_N files written before "imagecached(...)" existed , where the
//real on-disk filename was never recorded and has to be guessed from the ( untrusted , possibly wrong ) original
//upload name instead. addPostToThread() knows the real type from detectImageType() and never needs to guess.
void deriveCachedImageName( const char * originalFilename , unsigned int postIndex , char * outCachedName , unsigned int outCachedNameSize )
{
  char ext[16]="jpg"; //Legacy default : every image HabChan ever saved before fileCachedName existed was a plain image_N.jpg

  if (originalFilename!=0)
  {
    const char * dot = strrchr(originalFilename,'.');
    if ( (dot!=0) && (strlen(dot+1)>0) )
    {
      char candidate[16]={0};
      unsigned int i=0;
      for (i=0; (dot[1+i]!=0) && (i<sizeof(candidate)-1); i++) { candidate[i]=tolower((unsigned char) dot[1+i]); }
      candidate[i]=0;

      //Reuse the generated image-extension scanner.  Its matches are prefix
      //based, so the length checks below keep exactly the set the old strcmp()s
      //accepted ("jpgx" must not be treated as "jpg").  candidate is already
      //lowercased, matching the scanner's case-insensitive behaviour.
      unsigned int candidateLength=(unsigned int) strlen(candidate);
      unsigned int candidateType=scanFor_imageFiles(candidate,candidateLength);
      if ( ((candidateType==IMAGEFILES_JPG)&&(candidateLength==3)) ||
           ((candidateType==IMAGEFILES_JPEG)&&(candidateLength==4)) ||
           ((candidateType==IMAGEFILES_PNG)&&(candidateLength==3)) ||
           ((candidateType==IMAGEFILES_GIF)&&(candidateLength==3)) )
      {
        snprintf(ext,sizeof(ext),"%s",candidate);
      }
    }
  }

  snprintf(outCachedName,outCachedNameSize,"image_%u.%s",postIndex,ext);
}


int addPostToThread( const char * boardName ,  struct thread * newThread ,  struct post * newPost , const char * fileBytes , unsigned int fileBytesSize )
{
  if ( (boardName==0) || (newThread==0) || (newPost==0) ) { fprintf(stderr,"addPostToThread called with incorrect parameters\n"); return 0; }
  if ( newThread->replies==0 ) { fprintf(stderr,"addPostToThread : thread `%s` has no allocated replies\n",newThread->name); return 0; }
  if ( newThread->numberOfReplies >= newThread->maxNumberOfReplies ) { fprintf(stderr,"addPostToThread : thread `%s` is full\n",newThread->name); return 0; }

  unsigned int postIndex = newThread->numberOfReplies;
  struct post * storedPost = &newThread->replies[postIndex];
  memset(storedPost,0,sizeof(struct post));

  snprintf(storedPost->op,MAX_STRING_SIZE,"%s",newPost->op);
  snprintf(storedPost->password,MAX_STRING_SIZE,"%s",newPost->password);
  fillTimestampNow(&storedPost->creation);

  char ext[16]={0};
  if ( newPost->hasFile && (fileBytes!=0) && (fileBytesSize>0) &&
       detectImageType(fileBytes,fileBytesSize,ext,sizeof(ext)) )
  {
    snprintf(storedPost->fileOriginalName,MAX_STRING_SIZE,"%s",newPost->fileOriginalName);
    snprintf(storedPost->fileCachedName,MAX_STRING_SIZE,"image_%u.%s",postIndex,ext);

    char imagePath[MAX_FILE_PATH*2]={0};
    snprintf(imagePath,sizeof(imagePath),"%sboard/%s/%s/%s",dataRoot,boardName,newThread->name,storedPost->fileCachedName);

    if ( AmmServer_WriteFileFromMemory(imagePath,fileBytes,fileBytesSize) )
    {
      storedPost->hasFile=1;
      storedPost->fileType=FILETYPE_IMAGE;
      ++newThread->numberOfImages;

      char thumbName[MAX_STRING_SIZE+8]={0}; //+8 so the "thumb_" prefix cannot truncate a max length cached image name
      deriveThumbnailName(storedPost->fileCachedName,thumbName,sizeof(thumbName));
      char thumbPath[MAX_FILE_PATH*2]={0};
      snprintf(thumbPath,sizeof(thumbPath),"%sboard/%s/%s/%s",dataRoot,boardName,newThread->name,thumbName);
      generateThumbnail(imagePath,thumbPath); //Best effort : a full-size image is still shown if this fails
    } else
    {
      fprintf(stderr,"addPostToThread : failed to write image `%s`\n",imagePath);
      storedPost->hasFile=0;
      storedPost->fileOriginalName[0]=0;
      storedPost->fileCachedName[0]=0;
    }
  } else
  if ( newPost->hasFile )
  {
    fprintf(stderr,"addPostToThread : rejected attachment `%s` , not a recognized jpg/png/gif file\n",newPost->fileOriginalName);
    newPost->hasFile=0; //So the caller can tell the attachment did not make it in and say so
  }

  char postHeaderFilename[MAX_FILE_PATH*2]={0};
  snprintf(postHeaderFilename,sizeof(postHeaderFilename),"%sboard/%s/%s/header_%u",dataRoot,boardName,newThread->name,postIndex);
  savePostHeader(postHeaderFilename,storedPost);

  char postFilename[MAX_FILE_PATH*2]={0};
  snprintf(postFilename,sizeof(postFilename),"%sboard/%s/%s/post_%u",dataRoot,boardName,newThread->name,postIndex);
  storedPost->message = (newPost->message!=0) ? strdup(newPost->message) : strdup("");
  storedPost->messageSize = strlen(storedPost->message);
  savePostContent(postFilename,storedPost);

  ++newThread->numberOfReplies;
  fillTimestampNow(&newThread->lastReply);
  saveThreadStatus(boardName,newThread);

  return 1;
}












