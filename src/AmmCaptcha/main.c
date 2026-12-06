#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/random.h>
#include "imaging.h"
#include "img_warp.h"

/*
  FIX (predictable and replayable captchas) : The answer for a captcha used to be dictionary[captchaID % N] , with
  captchaID chosen by the client and the dictionary file public. Nothing tied an answer to one challenge : an attacker
  could request the image for the same ID over and over ( it only changed after an answer attempt ) and OCR the same
  known word under many distortions , answers could be replayed , the dictionary was re-shuffled with rand() seeded by
  time(NULL) , and two concurrent correct replies both passed because the check-then-swap was not atomic.
  Now every image request draws a NEW word with a CSPRNG and stores it server side under that captchaID ( the client
  side and the AmmCaptcha API stay the same ). AmmCaptcha_isReplyCorrect() consumes the challenge on the FIRST attempt ,
  right or wrong , under a lock , and challenges expire after CAPTCHA_LIFETIME_SECONDS. The challenge table has a fixed
  size , so flooding it can only evict other pending challenges , never grow memory.
*/
#define CAPTCHA_CHALLENGE_SLOTS   4096
#define CAPTCHA_LIFETIME_SECONDS  (10*60)
#define CAPTCHA_MAX_WORD_LENGTH   64

struct captchaChallenge
{
  unsigned int captchaID;
  time_t created;
  unsigned char active;
  char word[CAPTCHA_MAX_WORD_LENGTH];
};

static struct captchaChallenge challenges[CAPTCHA_CHALLENGE_SLOTS];
static pthread_mutex_t challengesLock = PTHREAD_MUTEX_INITIALIZER;


#include "../Hashmap/hashmap.h"

unsigned int fontX = 19 , fontY = 22;
struct Image fontRAW={0};
struct hashMap * captchaStrings=0;

int RenderString(struct Image * frame ,struct Image * font, unsigned int x,  unsigned int y , char * str)
{
  if ( (frame==0)||(font==0) ) { return 0;}
  if ( (frame->pixels==0)||(font->pixels==0) ) { return 0;}
  if (str==0) { return 0; }

  unsigned int i=0;
  unsigned int iLen=strlen(str);
  unsigned int drift=10 , column = 35;
  while ( i<iLen )
  {
    drift = 10; column = 35;
    if ( (str[i]>='a') && (str[i]<='z') )  {  drift=str[i]-'a';  column = 1; } else
    if ( (str[i]>='A') && (str[i]<='Z') )  {  drift=str[i]-'A';  column = 18; } else
    if ( (str[i]>='0') && (str[i]<='9') )  {  drift=str[i]-'0';  column = 35;  }
    //fprintf(stderr,"bitBltImage ");
    bitBltImage(frame,x,y,font, column , drift*fontY , fontX , fontY );

    x+=fontX-3;
    ++i;
  }

  return 1;
}

//Without a loaded dictionary there is nothing to ask , and the % below would divide by zero ( SIGFPE kills the server )
static int captchaReady()
{
    return ( (captchaStrings!=0) && (hashMap_GetCurrentNumberOfEntries(captchaStrings)>0) );
}

//Unpredictable random number for choosing words , rand() is seeded with the time and shared with the image effects
static unsigned int secureRandom()
{
  unsigned int value=0;
  if (getrandom(&value,sizeof(value),0)==(ssize_t) sizeof(value)) { return value; }
  int fd = open("/dev/urandom",O_RDONLY|O_CLOEXEC);
  if (fd>=0)
  {
    ssize_t got = read(fd,&value,sizeof(value));
    close(fd);
    if (got==(ssize_t) sizeof(value)) { return value; }
  }
  fprintf(stderr,"AmmCaptcha : no secure randomness available , captchas are weaker\n");
  return ((unsigned int) rand()<<16) ^ (unsigned int) rand();
}

static struct captchaChallenge * challengeSlot(unsigned int captchaID)
{
  //Spread consecutive IDs over the table ( Knuth multiplicative hash )
  return &challenges[ (captchaID*2654435761u) % CAPTCHA_CHALLENGE_SLOTS ];
}

//Issue a new challenge for captchaID ( replacing any previous one ) and copy its word out. Must hold challengesLock.
static int issueChallengeLocked(unsigned int captchaID,char * wordOut,unsigned int wordOutSize)
{
  unsigned int words = hashMap_GetCurrentNumberOfEntries(captchaStrings);
  if (words==0) { return 0; }
  //Rejection sampling avoids modulo bias , and words that do not fit our buffer are skipped
  unsigned int tries=0;
  for (tries=0; tries<64; tries++)
  {
    unsigned int r = secureRandom();
    if (r >= (0xFFFFFFFFu - (0xFFFFFFFFu % words))) { continue; }
    const char * word = hashMap_GetKeyAtIndex(captchaStrings,r % words);
    if ( (word==0) || (word[0]==0) || (strlen(word)>=CAPTCHA_MAX_WORD_LENGTH) ) { continue; }

    struct captchaChallenge * c = challengeSlot(captchaID);
    c->captchaID = captchaID;
    c->created   = time(0);
    c->active    = 1;
    snprintf(c->word,sizeof(c->word),"%s",word);
    snprintf(wordOut,wordOutSize,"%s",word);
    return 1;
  }
  return 0;
}

int AmmCaptcha_isReplyCorrect(unsigned int captchaID, char * reply)
{
   if ( (!captchaReady()) || (reply==0) ) { return 0; } //Fail closed , an uninitialized captcha accepts no replies

   int correct=0;
   pthread_mutex_lock(&challengesLock);
   struct captchaChallenge * c = challengeSlot(captchaID);
   if ( (c->active) && (c->captchaID==captchaID) )
   {
     //FIX : One attempt per challenge , right or wrong , consumed atomically so a correct answer can not be replayed
     //and two concurrent requests can not both pass. An expired challenge is never accepted.
     c->active=0;
     if ( (time(0)-c->created) <= CAPTCHA_LIFETIME_SECONDS ) { correct = (strcmp(reply,c->word)==0); }
     memset(c->word,0,sizeof(c->word));
   }
   pthread_mutex_unlock(&challengesLock);

   return correct;
}

//Only for the regression tests ( deliberately not in AmmCaptcha.h ) : the pending answer for a captchaID
int AmmCaptcha_answerForTesting(unsigned int captchaID,char * answer,unsigned int answerSize)
{
   int found=0;
   pthread_mutex_lock(&challengesLock);
   struct captchaChallenge * c = challengeSlot(captchaID);
   if ( (c->active) && (c->captchaID==captchaID) ) { snprintf(answer,answerSize,"%s",c->word); found=1; }
   pthread_mutex_unlock(&challengesLock);
   return found;
}

int AmmCaptcha_getCaptchaFrame(unsigned int captchaID, char *mem,unsigned long * mem_size)
{
  int success=0;
  if ( (!captchaReady()) || (mem==0) || (mem_size==0) ) { return 0; }
  //fprintf(stderr,"AmmCaptcha_getCaptchaFrame.. ");
  //FIX : every image request issues a fresh random word for this captchaID , so the same word is never rendered twice
  //( repeated renders of one word under different distortions make OCR easy ) , see the top of this file
  char word[CAPTCHA_MAX_WORD_LENGTH]={0};
  pthread_mutex_lock(&challengesLock);
  int issued = issueChallengeLocked(captchaID,word,sizeof(word));
  pthread_mutex_unlock(&challengesLock);
  if (!issued) { return 0; }

  struct Image * captcha = AmmCaptcha_createImage(300,70,3);
  if (captcha==0) { return 0; }
  //fprintf(stderr," RenderString");
  if ( RenderString(captcha,&fontRAW, 0 + rand()%200 ,  rand()%40, word) )
  {
   //fprintf(stderr,"Applying Swirl..");
   //Apply Swirling effect!
   coolPHPWave(captcha, 11,12,5,14);

   //fprintf(stderr,"Writing to JPEG");
   //WriteJPEGFile(captcha,"captcha.jpg");
   unsigned long written=*mem_size;
   if ( BasicImaging_SaveJPEGToMemory(captcha,(unsigned char*) mem,*mem_size,&written,90) )
   {
     *mem_size=written;
     success=1;
   }
   //fprintf(stderr,"Survived WriteJPEG");
  } else
  {
   fprintf(stderr,"Could not render string..\n");
  }

 AmmCaptcha_destroyImage(captcha);
 //fprintf(stderr,"Survived destroyImage");
 return success;
}


int AmmCaptcha_getJPEGFileFromPixels(char * pixels , unsigned int width , unsigned int height , unsigned int channels , char *mem,unsigned long * mem_size)
{
  fprintf(stderr,"AmmCaptcha_getJPEGFileFromPixels called\n");
  if (pixels==0)   { fprintf(stderr,"No input image to convert to JPEG\n");               return 0; }
  if (width==0)    { fprintf(stderr,"No input image width , can't convert to JPEG\n");    return 0; }
  if (height==0)   { fprintf(stderr,"No input image height , can't convert to JPEG\n");   return 0; }
  if (channels==0) { fprintf(stderr,"No input image channels , can't convert to JPEG\n"); return 0; }



  if (mem==0)       { fprintf(stderr,"No target memory location, can't convert to JPEG\n"); return 0; }
  if (mem_size==0)  { fprintf(stderr,"No target memory location size, can't convert to JPEG\n"); return 0; }
  if (*mem_size==0) { fprintf(stderr,"Zero target memory size, can't convert to JPEG\n"); return 0; }

  //struct Image * outputJPEGFile = createImage(width,height,channels);
  //memcpy(outputJPEGFile->pixels,pixels,width*height*channels);
  //Zero Copy..! A stack struct borrowing the caller's pixels - nothing is allocated or freed here
  fprintf(stderr,"Zero Copy conversion to JPEG\n");
  struct Image outputJPEGFile;
  memset(&outputJPEGFile,0,sizeof(struct Image));
  outputJPEGFile.pixels       = (unsigned char*) pixels;
  outputJPEGFile.width        = width;
  outputJPEGFile.height       = height;
  outputJPEGFile.channels     = channels;
  outputJPEGFile.bitsperpixel = channels*8;
  outputJPEGFile.image_size   = width*height*channels;

  unsigned long written=*mem_size;
  if ( BasicImaging_SaveJPEGToMemory(&outputJPEGFile,(unsigned char*) mem,*mem_size,&written,90) )
  {
   *mem_size=written;
   //WritePPM(outputJPEGFile,"AmmCaptcha_getJPEGFileFromPixels.pnm");
   //WriteJPEGFile(outputJPEGFile,"AmmCaptcha_getJPEGFileFromPixels.jpg");

   fprintf(stderr,"Survived WriteJPEG");

  return 1;
  }
 fprintf(stderr,"Failed converting memory block to JPEG \n");
 return 0;
}



int AmmCaptcha_copyCaptchaJPEGImageWithCopy(unsigned int captchaID, char *mem,unsigned long * mem_size)
{
  unsigned long frameLength = *mem_size; //10KB more than enough
  char * captchaFrame = (char *) malloc(sizeof(char) * frameLength);
  if (captchaFrame!=0)
  {
   //On failure frameLength is untouched , we used to copy that many uninitialized bytes back and report success
   if (!AmmCaptcha_getCaptchaFrame(captchaID,captchaFrame,&frameLength)) { free(captchaFrame); return 0; }
   fprintf(stderr,"Copying back %lu bytes of captcha.jpg\n",frameLength);
   memcpy(mem,captchaFrame,sizeof(char) * frameLength);
   fprintf(stderr,"Survived , marking frameLength as %lu \n",frameLength);
   *mem_size=frameLength;
   free(captchaFrame);
   return 1;
  } else
  {
   fprintf(stderr,"Could not allocate frame for captcha image ( size %lu ) \n",frameLength);
  }
 return 0;
}


int AmmCaptcha_loadDictionary(char * dictFilename)
{
 if (captchaStrings!=0) { hashMap_Destroy(captchaStrings); captchaStrings=0; } //Reloading must not leak the old one
 if (dictFilename==0) { return 0; }
 FILE *fd=0;
 fd = fopen(dictFilename,"r");
 if (fd==0) { fprintf(stderr,"Could not loadDictionary %s \n",dictFilename); return 0; }

 captchaStrings = hashMap_Create(32889,1000,0,0 /*does not require sorting..!*/);
 if (captchaStrings==0) { fprintf(stderr,"Could not loadDictionary %s \n",dictFilename); fclose(fd); return 0; }

  char str[256]={0};
  //Width-limited ( %s overflowed str on long words ) , and looping on fscanf's result instead of feof() stops the
  //last word from being added twice when the file ends with a newline
  while (fscanf(fd, "%255s", str)==1)
  {
    hashMap_Add(captchaStrings,str,0,0);
  }
  fclose(fd);
  return 1;
}



int AmmCaptcha_initialize(char * font,char * dictFilename)
{
  int retres=0;
  if (fontRAW.pixels!=0) { free(fontRAW.pixels); memset(&fontRAW,0,sizeof(fontRAW)); } //Re-initializing must not leak the old font
  if (font==0) { retres=AmmCaptcha_readPPM(&fontRAW,"font.ppm",0); } else
               { retres=AmmCaptcha_readPPM(&fontRAW,font,0); }
  if (!retres) { fprintf(stderr,"Could not read font for captcha system\n"); return 0; }

  srand (time(NULL));
  return AmmCaptcha_loadDictionary(dictFilename);
}


int AmmCaptcha_destroy()
{
  //FIX : pending challenges belong to the dictionary that is going away
  pthread_mutex_lock(&challengesLock);
  memset(challenges,0,sizeof(challenges));
  pthread_mutex_unlock(&challengesLock);

  hashMap_Destroy(captchaStrings);
  captchaStrings=0; //Later calls see "not initialized" instead of a freed hashmap

  //Font RAW is a stack variable , do not destroy it!
  //destroyImage(&fontRAW);
  if(fontRAW.pixels!=0) { free(fontRAW.pixels); }
  memset(&fontRAW,0,sizeof(fontRAW));
  return 1;
}


int testAmmCaptcha()
{
    AmmCaptcha_initialize("font.ppm","ourDictionaryCaptcha.txt");

    struct Image * captcha = AmmCaptcha_createImage(300,70,3);

    RenderString(captcha,&fontRAW, 0 ,  20, "AmmarServer FTW");
    AmmCaptcha_writePPM(captcha,"captcha.ppm");

    coolPHPWave(captcha, 11,12,5,14);
    BasicImaging_SaveJPEG(captcha,"captcha.jpg",75);

   /*
    RenderString(captcha,&fontRAW, 0 ,  30, "abcdefghijklmnopqrstuvwxyz");
    RenderString(captcha,&fontRAW, 0 ,  50, "ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    RenderString(captcha,&fontRAW, 0 ,  70, "0123456789");

    RenderString(captcha,&fontRAW, 0 ,  90, "ABCDTest123");

    RenderString(captcha,&fontRAW, 0 ,  120, "012345Test123");*/



    //warpImage(captcha,  40, 120 ,  60 , 150);



    AmmCaptcha_destroy();

    return 0;
}
