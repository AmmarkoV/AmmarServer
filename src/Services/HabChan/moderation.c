#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "state.h"
#include "thread.h"
#include "post.h"
#include "moderation.h"

#include "../../AmmServerlib/AmmServerlib.h"

//FIX : only the full image was deleted , its thumbnail stayed available
static void deletePostImage(const char * boardName , const char * threadName , const char * cachedName)
{
  char imagePath[MAX_FILE_PATH*2]={0};
  snprintf(imagePath,sizeof(imagePath),"%sboard/%s/%s/%s",dataRoot,boardName,threadName,cachedName);
  unlink(imagePath);

  char thumbName[MAX_STRING_SIZE+8]={0};
  deriveThumbnailName(cachedName,thumbName,sizeof(thumbName));
  snprintf(imagePath,sizeof(imagePath),"%sboard/%s/%s/%s",dataRoot,boardName,threadName,thumbName);
  unlink(imagePath);
}


int deleteReply(const char * boardName , struct thread * t , unsigned int postIndex , const char * password)
{
  if ( (boardName==0) || (t==0) || (password==0) ) { return 0; }
  if ( (postIndex==0) || (postIndex>=t->numberOfReplies) ) { return 0; } //postIndex 0 is the OP , handled by deleteThread()

  struct post * p = &t->replies[postIndex];
  if (p->deleted) { return 0; }
  if ( (strlen(p->password)==0) || (strcmp(p->password,password)!=0) ) { return 0; }

  if ( p->hasFile && (strlen(p->fileCachedName)>0) )
  {
    deletePostImage(boardName,t->name,p->fileCachedName);
    if (t->numberOfImages>0) { --t->numberOfImages; }
  }

  p->deleted=1;
  p->hasFile=0;
  p->fileOriginalName[0]=0;
  p->fileCachedName[0]=0;
  if (p->message!=0) { free(p->message); }
  p->message=strdup("");
  p->messageSize=0;

  char headerPath[MAX_FILE_PATH*2]={0};
  snprintf(headerPath,sizeof(headerPath),"%sboard/%s/%s/header_%u",dataRoot,boardName,t->name,postIndex);
  savePostHeader(headerPath,p);

  char postPath[MAX_FILE_PATH*2]={0};
  snprintf(postPath,sizeof(postPath),"%sboard/%s/%s/post_%u",dataRoot,boardName,t->name,postIndex);
  savePostContent(postPath,p);

  saveThreadStatus(boardName,t);

  return 1;
}


int deleteThread(const char * boardName , struct thread * t , const char * password)
{
  if ( (boardName==0) || (t==0) || (password==0) ) { return 0; }
  if (t->deleted) { return 0; }
  if ( (strlen(t->password)==0) || (strcmp(t->password,password)!=0) ) { return 0; }

  //FIX : only the first picture was deleted , the ones of the replies could still be downloaded. The headers and
  //texts stay on disk , nothing serves them once the thread is marked as deleted
  unsigned int i;
  for (i=0; i<t->numberOfReplies; i++)
  {
    if ( (t->replies[i].hasFile) && (strlen(t->replies[i].fileCachedName)>0) )
       { deletePostImage(boardName,t->name,t->replies[i].fileCachedName); }
  }

  t->deleted=1;
  saveThreadStatus(boardName,t);

  return 1;
}


void * processDeletePost(struct AmmServer_DynamicRequest * rqst)
{
  char boardName[MAX_STRING_SIZE]={0};
  char threadName[MAX_STRING_SIZE]={0};
  char password[MAX_STRING_SIZE]={0};
  char postIndexStr[32]={0};

  _POSTcpy(rqst,"board",boardName,MAX_STRING_SIZE);
  _POSTcpy(rqst,"thread",threadName,MAX_STRING_SIZE);
  _POSTcpy(rqst,"postpassword",password,MAX_STRING_SIZE);
  _POSTcpy(rqst,"postindex",postIndexStr,sizeof(postIndexStr));
  unsigned int postIndex = (unsigned int) atoi(postIndexStr);

  unsigned int success=0;
  const char * message = "Delete failed : wrong password";

  unsigned long boardIndex=0;
  unsigned long encoded=0;
  if ( hashMap_GetULongPayload(boardHashMap,boardName,&boardIndex) &&
       findThreadInHashMap(boardName,threadName,&encoded) &&
       ( (encoded / MAX_THREADS_PER_BOARD) == boardIndex ) )
  {
    struct thread * t = &ourSite.boards[boardIndex].threads[encoded % MAX_THREADS_PER_BOARD];

    if (!t->deleted)
    {
      if (postIndex==0)
      {
        if ( deleteThread(boardName,t,password) ) { success=1; message="Thread deleted"; }
      } else
      {
        if ( deleteReply(boardName,t,postIndex,password) ) { success=1; message="Post deleted"; }
      }
    }
  }

  //boardName and threadName came in from a POST request and are reflected into the page below , so they
  //must be HTML-escaped first ( as everywhere else in HabChan ) - otherwise a crafted board/thread value
  //breaks out of the attribute and injects markup/script ( reflected XSS , reachable even on the failure
  //path since both are reflected regardless of success ).
  char escapedBoard[MAX_STRING_SIZE*6]={0};
  AmmServer_HTMLEscape(boardName,escapedBoard,sizeof(escapedBoard));
  char escapedThread[MAX_STRING_SIZE*6]={0};
  AmmServer_HTMLEscape(threadName,escapedThread,sizeof(escapedThread));

  char redirectURL[MAX_STRING_SIZE*13]={0};
  if ( success && (postIndex==0) )
  {
    snprintf(redirectURL,sizeof(redirectURL),"threadIndexView.html?board=%s",escapedBoard);
  } else
  {
    snprintf(redirectURL,sizeof(redirectURL),"threadView.html?board=%s&thread=%s",escapedBoard,escapedThread);
  }

  snprintf(rqst->content,rqst->MAXcontentSize,
           "<html><head><meta http-equiv=\"refresh\" content=\"1; url=%s\"></head><body>%s</body></html>",
           redirectURL,message);
  rqst->contentSize=strlen(rqst->content);

  return 0;
}
