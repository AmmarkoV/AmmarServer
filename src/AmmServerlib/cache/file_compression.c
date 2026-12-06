#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../AmmServerlib.h"
#include "../server_configuration.h"
#include "../tools/http_tools.h"

#include "file_caching.h"
#include "file_compression.h"

#if ENABLE_COMPRESSION
#include <zlib.h>
#endif

/*
int compress2(Bytef * dest, uLongf * destLen, const Bytef * source, uLong sourceLen, int level);

Description

The compress2() function shall attempt to compress sourceLen bytes of data in the buffer source, placing the result in the buffer dest, at the level described by level. The level supplied shall be a value between 0 and 9, or the value Z_DEFAULT_COMPRESSION. A level of 1 requests
the highest speed, while a level of 9 requests the highest compression. A level of 0 indicates that no compression should be used, and the output shall be the same as the input.

On entry, destLen should point to a value describing the size of the dest buffer. The application should ensure that this value be at least (sourceLen � 1.001) + 12. On successful exit,
the variable referenced by destLen shall be updated to hold the length of compressed data in dest.

The compress() function is equivalent to compress2() with a level of Z_DEFAULT_LEVEL.
Return Value

On success, compress2() shall return Z_OK. Otherwise, compress2() shall return a value to indicate the error.
*/

/*
   This function should populate cache[*index].compressed_mem_filesize and cache[*index].compressed_mem with a compressed version
   of the file in  cache[*index].mem
*/
int CreateCompressedVersionofCachedResource(struct AmmServer_Instance * instance,unsigned int index,unsigned int compression_level)
{
  if (!ENABLE_COMPRESSION) { return 0; }

  struct cache_item * cache = (struct cache_item *) instance->cache;


  //Todo check file type , if it is jpg , zip etc it doesnt need compression..!
  if ( cache[index].contentTypeID!=TEXT ) { fprintf(stderr,"The content is not text , so we wont go in the trouble of compressing it ( complvl = %u ) ..\n",compression_level); return 0; }
  //If it is css html etc compression would be very nice..

  int return_value = 0;

  if ( (cache[index].contentSize==0)||(cache[index].content==0) )
     {
       fprintf(stderr,"Cannot create Compressed content for non-existant buffer..!\n");
       return 0;
     }
  if (*cache[index].contentSize==0)
     {
       fprintf(stderr,"Cannot create Compressed content for existant but empty buffer ..!\n");
       return 0;
     }

  //We free compressed buffers outside of the ENABLE_COMPRESSION precompiler selector , aftere the next 2 steps we have a clean state and so we are ready to allocate
  //memory for the compressed content
  if (cache[index].compressedContent!=0)
      {
        free(cache[index].compressedContent);
        cache[index].compressedContent=0;
        if (cache[index].compressedContentSize!=0)
             {
               cache_CountMemoryUsageFreeOperation(instance,*cache[index].compressedContentSize);
             }
      }

  if (cache[index].compressedContentSize!=0)
      {
        free(cache[index].compressedContentSize);
        cache[index].compressedContentSize=0;
      }


  #if ENABLE_COMPRESSION
  //When compression is disabled we shouldn't link with -lz so we remove all calls to zlib stuff ( they are marked with a ZLIB CALL ) ..!
  /*
   FIX : this block did not compile , so ENABLE_COMPRESSION=1 could not be built at all. It used the old cache_item
   names ( mem , filesize , compressed_mem , compressed_mem_filesize ) instead of content , contentSize ,
   compressedContent and compressedContentSize , and a WeCanCommitMoreMemoryForCaching that no longer exists
   ( instance_WeCanCommitMoreMemory replaced it ). The two mallocs were also unchecked , and the realloc accounting
   counted the new size as allocated before subtracting the estimate , so it under-reported only if nothing raced.
  */
  uLong sourceSize = (uLong) *cache[index].contentSize;
  unsigned long initial_compressed_buffer_filesize_estimation = compressBound(sourceSize); /*!ZLIB CALL!*/

  if (!instance_WeCanCommitMoreMemory(instance,initial_compressed_buffer_filesize_estimation)) { return 0; }

  char * compressed = (char * ) malloc(sizeof (char) * ( initial_compressed_buffer_filesize_estimation ));
  unsigned long * compressedSize = (unsigned long * ) malloc(sizeof (unsigned long));
  if ( (compressed==0) || (compressedSize==0) )
  {
    fprintf(stderr,"Compressed buffer was not created , Insufficient memory..\n");
    free(compressed);
    free(compressedSize);
    return 0;
  }
  //We dont need to clear this buffer , it is a waste of time .. It will get filled in one step , so lets conserve CPU time..

  uLongf destinationSize = (uLongf) initial_compressed_buffer_filesize_estimation;
  int res=compress2( /*!ZLIB CALL!*/
                     (Bytef*) compressed,                 //Destination *Compressed* file
                     &destinationSize,                    //Destination filesize (this will change so we pass a pointer)..
                     (const Bytef*) cache[index].content, //Source UNCompressed file
                     sourceSize,                          //Source filesize ( this wont change so we pass it by value )
                     (int) compression_level);            //The compression level ( this needs some thought..! )
  if (Z_OK==res)
   {
     unsigned long usedSize = (unsigned long) destinationSize;
     //If compression was a success we probably used less memory than what we thought we would before the procedure..
     //In case that the saved memory is less than a preset number of bytes it may not be worth it to make the realloc call..!
     if ( (usedSize>0) && (REALLOC_TO_SAVE_MORE_THAN_THIS_NUMBER_BYTES<initial_compressed_buffer_filesize_estimation-usedSize) )
     {
      char * better_fit = (char*) realloc ( compressed , usedSize );
      if (better_fit!=0) { compressed=better_fit; }
     }
     *compressedSize = usedSize;
     cache_CountMemoryUsageAllocateOperation(instance,usedSize);
     cache[index].compressedContentSize = compressedSize;
     cache[index].compressedContent     = compressed;
     //Finally , very important , never forget to mark the operation as successfull!
     return_value = 1;
   } else
  {
   if ( Z_BUF_ERROR==res )  { fprintf(stderr,"Compressed buffer was not created , The created buffer ( %lu bytes ) was not large enough to hold the compressed data.\n",initial_compressed_buffer_filesize_estimation); } else
   if ( Z_MEM_ERROR == res) { fprintf(stderr,"Compressed buffer was not created , Insufficient memory..\n"); } else
   if ( Z_STREAM_ERROR == res ) { fprintf(stderr,"Compressed buffer was not created , The compression level was not Z_DEFAULT_LEVEL, or was not between 0 and 9...\n"); }
   //Compression failed so we will now free our buffers..!
   free(compressedSize);
   free(compressed);
  }
  #endif

  return return_value;
}

/* ---------------------------------------------------------------------------------------------------------------------------------------
   The 3 functions that follow are aliases with different compression levels for the  CreateCompressedVersionofCachedResource(index,level);
   ---------------------------------------------------------------------------------------------------------------------------------------
*/
int CreateCompressedVersionofDynamicContent(struct AmmServer_Instance * instance,unsigned int index)
{
  if ( (!ENABLE_COMPRESSION) || (!ENABLE_DYNAMIC_CONTENT_COMPRESSION) ) { return 0; }
  //Dynamic Content should be compressed FAST! so 1 compression level
  return CreateCompressedVersionofCachedResource(instance,index,1);
}

int CreateCompressedVersionofStaticContent(struct AmmServer_Instance * instance,unsigned int index)
{
  if (!ENABLE_COMPRESSION) { return 0; }
  return CreateCompressedVersionofCachedResource(instance,index,3);
}

int CreateCompressedVersionofStaticContentPreloading(struct AmmServer_Instance * instance,unsigned int index)
{
  if (!ENABLE_COMPRESSION) { return 0; }
  return CreateCompressedVersionofCachedResource(instance,index,9);
}
/*
 --------------------------------------------------------------------------------------
 --------------------------------------------------------------------------------------



 --------------------------------------------------------------------------------------
 --------------------------------------------------------------------------------------
*/
