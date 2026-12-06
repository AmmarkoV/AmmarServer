/*
AmmarServer , HTTP Server Library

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

/* The JSON an API mode handler needs and nothing more : read one string field out of a request body ,
 * escape text into a response. A hand written parser rather than a dependency , because that whole surface
 * is one object with one string field coming in and fixed-shape objects going out. See AmmServerlib.h for
 * what these two do ; everything else in here is private to them. */
#include <string.h>
#include <stdint.h>
#if defined(__SSE2__)
 #include <emmintrin.h>
#endif

#include "json_tools.h"

struct JsonParser
{
   const char * doc;
   unsigned int length;
   unsigned int at;

   /* Set while descending into the one field the caller asked for, so its string value is captured in the
    * same pass that validates it. */
   const char * wantedField;
   unsigned int depth;
   char * out;
   unsigned int outSize;
   unsigned int outLength;     /* bytes the value needs, which can exceed outSize */
   int found;
   int foundIsString;
};

static void SkipWhitespace(struct JsonParser * p)
{
  while (p->at < p->length)
   {
     char c = p->doc[p->at];
     if ( (c==' ') || (c=='\t') || (c=='\n') || (c=='\r') ) { ++p->at; } else { break; }
   }
}

static void EmitDecodedByte(struct JsonParser * p,int capture,char byte)
{
  if (!capture) { return; }
  if (p->outLength < p->outSize) { p->out[p->outLength] = byte; }
  ++p->outLength;
}

/* A \uXXXX escape, encoded out as UTF-8. Surrogate pairs are joined so characters outside the BMP survive. */
static int ParseUnicodeEscape(struct JsonParser * p,int capture)
{
  unsigned int codepoint=0;
  unsigned int i=0;

  if (p->at+4 > p->length) { return 0; }
  for (i=0; i<4; i++)
   {
     char c = p->doc[p->at+i];
     unsigned int digit=0;
     if      ( (c>='0') && (c<='9') ) { digit = (unsigned int)(c-'0');      }
     else if ( (c>='a') && (c<='f') ) { digit = (unsigned int)(c-'a')+10;   }
     else if ( (c>='A') && (c<='F') ) { digit = (unsigned int)(c-'A')+10;   }
     else { return 0; }
     codepoint = (codepoint<<4) | digit;
   }
  p->at += 4;

  if ( (codepoint>=0xD800) && (codepoint<=0xDBFF) )
   {
     /* high surrogate - a low one has to follow for this to be a character at all */
     if ( (p->at+6 <= p->length) && (p->doc[p->at]=='\\') && (p->doc[p->at+1]=='u') )
      {
        unsigned int low=0;
        for (i=0; i<4; i++)
         {
           char c = p->doc[p->at+2+i];
           unsigned int digit=0;
           if      ( (c>='0') && (c<='9') ) { digit = (unsigned int)(c-'0');    }
           else if ( (c>='a') && (c<='f') ) { digit = (unsigned int)(c-'a')+10; }
           else if ( (c>='A') && (c<='F') ) { digit = (unsigned int)(c-'A')+10; }
           else { return 0; }
           low = (low<<4) | digit;
         }
        if ( (low<0xDC00) || (low>0xDFFF) ) { return 0; }
        p->at += 6;
        codepoint = 0x10000 + ((codepoint-0xD800)<<10) + (low-0xDC00);
      } else { return 0; }
   }
  else if ( (codepoint>=0xDC00) && (codepoint<=0xDFFF) ) { return 0; } /* lone low surrogate */

  if (codepoint<0x80)
   { EmitDecodedByte(p,capture,(char) codepoint); }
  else if (codepoint<0x800)
   {
     EmitDecodedByte(p,capture,(char)(0xC0 | (codepoint>>6)));
     EmitDecodedByte(p,capture,(char)(0x80 | (codepoint & 0x3F)));
   }
  else if (codepoint<0x10000)
   {
     EmitDecodedByte(p,capture,(char)(0xE0 | (codepoint>>12)));
     EmitDecodedByte(p,capture,(char)(0x80 | ((codepoint>>6) & 0x3F)));
     EmitDecodedByte(p,capture,(char)(0x80 | (codepoint & 0x3F)));
   }
  else
   {
     EmitDecodedByte(p,capture,(char)(0xF0 | (codepoint>>18)));
     EmitDecodedByte(p,capture,(char)(0x80 | ((codepoint>>12) & 0x3F)));
     EmitDecodedByte(p,capture,(char)(0x80 | ((codepoint>>6) & 0x3F)));
     EmitDecodedByte(p,capture,(char)(0x80 | (codepoint & 0x3F)));
   }

  return 1;
}

/* Consume a string. With capture set, its decoded bytes go to p->out ; nameStart/nameLength come back
 * pointing at the raw ( still escaped ) bytes, which is all a key comparison needs. */
static int ParseString(struct JsonParser * p,int capture,const char ** rawStart,unsigned int * rawLength)
{
  if ( (p->at>=p->length) || (p->doc[p->at]!='"') ) { return 0; }
  ++p->at;

  unsigned int start=p->at;
  if (capture) { p->outLength=0; }

  while (p->at < p->length)
   {
     unsigned char c = (unsigned char) p->doc[p->at];

     if (c=='"')
      {
        if (rawStart!=0)  { *rawStart = p->doc+start;  }
        if (rawLength!=0) { *rawLength = p->at-start;  }
        ++p->at;
        return 1;
      }

     if (c=='\\')
      {
        ++p->at;
        if (p->at>=p->length) { return 0; }
        char escaped = p->doc[p->at];
        ++p->at;
        switch (escaped)
         {
           case '"'  : EmitDecodedByte(p,capture,'"');  break;
           case '\\' : EmitDecodedByte(p,capture,'\\'); break;
           case '/'  : EmitDecodedByte(p,capture,'/');  break;
           case 'b'  : EmitDecodedByte(p,capture,'\b'); break;
           case 'f'  : EmitDecodedByte(p,capture,'\f'); break;
           case 'n'  : EmitDecodedByte(p,capture,'\n'); break;
           case 'r'  : EmitDecodedByte(p,capture,'\r'); break;
           case 't'  : EmitDecodedByte(p,capture,'\t'); break;
           case 'u'  : if (!ParseUnicodeEscape(p,capture)) { return 0; } break;
           default   : return 0; /* not an escape JSON defines */
         };
        continue;
      }

     if (c<0x20) { return 0; } /* a raw control character is not allowed inside a JSON string */

     EmitDecodedByte(p,capture,(char) c);
     ++p->at;
   }

  return 0; /* ran out of document before the closing quote */
}

static int ParseNumber(struct JsonParser * p)
{
  unsigned int start=p->at;

  if ( (p->at<p->length) && (p->doc[p->at]=='-') ) { ++p->at; }

  if ( (p->at>=p->length) || (p->doc[p->at]<'0') || (p->doc[p->at]>'9') ) { return 0; }
  if (p->doc[p->at]=='0') { ++p->at; }
  else { while ( (p->at<p->length) && (p->doc[p->at]>='0') && (p->doc[p->at]<='9') ) { ++p->at; } }

  if ( (p->at<p->length) && (p->doc[p->at]=='.') )
   {
     ++p->at;
     if ( (p->at>=p->length) || (p->doc[p->at]<'0') || (p->doc[p->at]>'9') ) { return 0; }
     while ( (p->at<p->length) && (p->doc[p->at]>='0') && (p->doc[p->at]<='9') ) { ++p->at; }
   }

  if ( (p->at<p->length) && ((p->doc[p->at]=='e')||(p->doc[p->at]=='E')) )
   {
     ++p->at;
     if ( (p->at<p->length) && ((p->doc[p->at]=='+')||(p->doc[p->at]=='-')) ) { ++p->at; }
     if ( (p->at>=p->length) || (p->doc[p->at]<'0') || (p->doc[p->at]>'9') ) { return 0; }
     while ( (p->at<p->length) && (p->doc[p->at]>='0') && (p->doc[p->at]<='9') ) { ++p->at; }
   }

  return (p->at>start);
}

static int ParseLiteral(struct JsonParser * p,const char * literal)
{
  unsigned int length = strlen(literal);
  if (p->at+length > p->length) { return 0; }
  if (memcmp(p->doc+p->at,literal,length)!=0) { return 0; }
  p->at += length;
  return 1;
}

static int ParseValue(struct JsonParser * p);

static int ParseObject(struct JsonParser * p)
{
  ++p->at; /* '{' */
  ++p->depth;
  SkipWhitespace(p);

  if ( (p->at<p->length) && (p->doc[p->at]=='}') ) { ++p->at; --p->depth; return 1; }

  while (1)
   {
     SkipWhitespace(p);

     const char * nameStart=0;
     unsigned int nameLength=0;
     if (!ParseString(p,0,&nameStart,&nameLength)) { return 0; }

     SkipWhitespace(p);
     if ( (p->at>=p->length) || (p->doc[p->at]!=':') ) { return 0; }
     ++p->at;
     SkipWhitespace(p);

     /* The wanted field is only the wanted field at the top level, and only the first time it appears. */
     int isWanted = ( (p->depth==1) && (!p->found) &&
                      (nameLength==strlen(p->wantedField)) &&
                      (memcmp(nameStart,p->wantedField,nameLength)==0) );

     if (isWanted)
      {
        p->found=1;
        p->foundIsString = ( (p->at<p->length) && (p->doc[p->at]=='"') );
        if (p->foundIsString)
         {
           if (!ParseString(p,1,0,0)) { return 0; }
         } else
         {
           if (!ParseValue(p)) { return 0; }
         }
      } else
      {
        if (!ParseValue(p)) { return 0; }
      }

     SkipWhitespace(p);
     if (p->at>=p->length) { return 0; }
     if (p->doc[p->at]==',') { ++p->at; continue; }
     if (p->doc[p->at]=='}') { ++p->at; --p->depth; return 1; }
     return 0;
   }
}

static int ParseArray(struct JsonParser * p)
{
  ++p->at; /* '[' */
  ++p->depth;
  SkipWhitespace(p);

  if ( (p->at<p->length) && (p->doc[p->at]==']') ) { ++p->at; --p->depth; return 1; }

  while (1)
   {
     if (!ParseValue(p)) { return 0; }
     SkipWhitespace(p);
     if (p->at>=p->length) { return 0; }
     if (p->doc[p->at]==',') { ++p->at; SkipWhitespace(p); continue; }
     if (p->doc[p->at]==']') { ++p->at; --p->depth; return 1; }
     return 0;
   }
}

static int ParseValue(struct JsonParser * p)
{
  SkipWhitespace(p);
  if (p->at>=p->length) { return 0; }

  /* Nesting this deep is not something the API has any use for, and the recursion here follows the
   * document's own shape, so it is capped rather than left to the stack to discover. */
  if (p->depth>32) { return 0; }

  switch (p->doc[p->at])
   {
     case '{'  : return ParseObject(p);
     case '['  : return ParseArray(p);
     case '"'  : return ParseString(p,0,0,0);
     case 't'  : return ParseLiteral(p,"true");
     case 'f'  : return ParseLiteral(p,"false");
     case 'n'  : return ParseLiteral(p,"null");
     default   : return ParseNumber(p);
   };
}

static int GetStringFieldCanonical(const char * doc,unsigned int docLength,const char * field,
                                   char * out,unsigned int outSize,unsigned int * outLength);

enum AmmServer_JSONFieldResult AmmServer_JSONGetStringField(
                                         const char * doc,
                                         unsigned int docLength,
                                         const char * field,
                                         char * out,
                                         unsigned int outSize,
                                         unsigned int * outLength
                                       )
{
  struct JsonParser p={0};
  p.doc=doc;
  p.length=docLength;
  p.wantedField=field;
  p.out=out;
  p.outSize=outSize;

  *outLength=0;
  //FIX : out[0] and out[outSize-1] were written unconditionally , so outSize==0 ( a caller only asking how long
  //the value is , or one whose buffer arithmetic reached 0 ) wrote one byte before or at the start of a buffer it
  //does not own , and out[outSize-1] became out[0xFFFFFFFF]. With no room nothing is written at all , the parser
  //itself only stores bytes below outSize , and *outLength still reports the length the value needs.
  if ( (out!=0) && (outSize>0) ) { out[0]=0; } else { outSize=0; p.outSize=0; }

  if ( (doc==0) || (docLength==0) ) { return AMMSERVER_JSON_MALFORMED; }

  if (GetStringFieldCanonical(doc,docLength,field,out,outSize,outLength)) { return AMMSERVER_JSON_FIELD_OK; }

  if (!ParseValue(&p)) { return AMMSERVER_JSON_MALFORMED; }

  /* Trailing garbage makes the whole document invalid, not just ignorable. */
  SkipWhitespace(&p);
  if (p.at!=p.length) { return AMMSERVER_JSON_MALFORMED; }

  if ( (!p.found) || (!p.foundIsString) ) { return AMMSERVER_JSON_FIELD_NOT_A_STRING; }

  *outLength = p.outLength;
  if (outSize>0) //FIX : see above , no terminator without room for one
   { if (p.outLength < outSize) { out[p.outLength]=0; } else { out[outSize-1]=0; } }

  return AMMSERVER_JSON_FIELD_OK;
}

/* Does any of these eight bytes need escaping : a quote , a backslash , or a control character below 0x20 ?
 * Each test is the usual "has a byte below n" / "has a zero byte" word trick , exact as a yes or no for the
 * word ( it may not say which byte ) , and bytes of 0x80 and over ( UTF-8 ) never match. */
static int JSONEscapeNeededIn8(const char * at)
{
  uint64_t v;
  memcpy(&v,at,sizeof(v));
  const uint64_t ones = 0x0101010101010101ULL;
  const uint64_t high = 0x8080808080808080ULL;
  uint64_t control = (v - 0x20*ones) & ~v;
  uint64_t quote   = v ^ (0x22*ones);  quote     = (quote - ones) & ~quote;
  uint64_t slash   = v ^ (0x5C*ones);  slash     = (slash - ones) & ~slash;
  return ( (control|quote|slash) & high ) != 0;
}

#if defined(__SSE2__)
/* Which of these sixteen bytes need escaping , one bit each , the first byte lowest : at most 0x1F ( unsigned ,
 * so UTF-8 bytes never match ) , a quote or a backslash. */
static inline unsigned int JSONEscapeMask16(__m128i v)
{
  const __m128i quote = _mm_set1_epi8('"');
  const __m128i slash = _mm_set1_epi8('\\');
  const __m128i below = _mm_set1_epi8(0x1F);
  __m128i hit = _mm_or_si128( _mm_or_si128(_mm_cmpeq_epi8(v,quote),_mm_cmpeq_epi8(v,slash)) ,
                              _mm_cmpeq_epi8(_mm_max_epu8(v,below),below) );
  return (unsigned int) _mm_movemask_epi8(hit);
}
#endif

/* Whether any byte of the text is one JSONEscapeMask16 / JSONEscapeNeededIn8 look for. Blocks overlap at the end
 * rather than reading past it. */
static int JSONTextNeedsEscaping(const char * text,unsigned int length)
{
  unsigned int i=0;
#if defined(__SSE2__)
  if (length>=16)
  {
    for (i=0; i+16<=length; i+=16) { if (JSONEscapeMask16(_mm_loadu_si128((const __m128i *) (text+i)))) { return 1; } }
    return ( (i<length) && (JSONEscapeMask16(_mm_loadu_si128((const __m128i *) (text+length-16)))!=0) );
  }
#endif
  for (i=0; i+8<=length; i+=8) { if (JSONEscapeNeededIn8(text+i)) { return 1; } }
  if ( (i<length) && (length>=8) ) { return JSONEscapeNeededIn8(text+length-8); }
  for (; i<length; i++)
  {
    unsigned char c = (unsigned char) text[i];
    if ( (c<0x20) || (c=='"') || (c=='\\') ) { return 1; }
  }
  return 0;
}

/* The shape a client almost always sends : exactly {"<field>":"<text>"} , compact , with nothing in the text to
 * unescape ( no backslash , quote or control character ). Such a document is valid and the field's value is the
 * text as it stands , so one scan of it does the parser's whole job , with the same output. Anything else
 * returns 0 , and the full parser decides. */
static int GetStringFieldCanonical(const char * doc,unsigned int docLength,const char * field,
                                   char * out,unsigned int outSize,unsigned int * outLength)
{
  unsigned int fieldLength=0;
  while (field[fieldLength]!=0)
  {
    unsigned char c = (unsigned char) field[fieldLength];
    if ( (c<0x20) || (c=='"') || (c=='\\') ) { return 0; } /* a name only the parser can judge */
    ++fieldLength;
  }

  /* {"  field  ":"  text  "} */
  if (docLength<fieldLength+7) { return 0; }
  if ( (doc[0]!='{') || (doc[1]!='"') || (memcmp(doc+2,field,fieldLength)!=0) ) { return 0; }
  if ( (doc[fieldLength+2]!='"') || (doc[fieldLength+3]!=':') || (doc[fieldLength+4]!='"') ) { return 0; }
  if ( (doc[docLength-2]!='"') || (doc[docLength-1]!='}') ) { return 0; }

  const char * text = doc+fieldLength+5;
  unsigned int textLength = docLength-fieldLength-7;
  if (JSONTextNeedsEscaping(text,textLength)) { return 0; }

  *outLength = textLength;
  if (outSize==0) { return 1; } //FIX : nowhere to copy to ( see AmmServer_JSONGetStringField ) , only the length
  memcpy(out,text,(textLength<outSize) ? textLength : outSize);
  if (textLength<outSize) { out[textLength]=0; } else { out[outSize-1]=0; }
  return 1;
}

unsigned int AmmServer_JSONEscape(const char * in,unsigned int inLength,char * out,unsigned int outSize)
{
  static const char hex[]="0123456789abcdef";
  unsigned int written=0;
  unsigned int i=0;
#if defined(__SSE2__)
  unsigned int runStart=0; //in[runStart..i) went out unchanged , ending at out+written
#endif

  while (i<inLength)
   {
     /* Almost all text needs no escaping. Where the output has room to spare , the text is copied while it is
      * scanned , in whole blocks , and a block that holds a byte to escape only counts up to it ( the rest of
      * what was stored is written over next ). Otherwise , find the next byte to escape and copy everything
      * before it in one go. */
#if defined(__SSE2__)
     while ( (i+16<=inLength) && (written+16<=outSize) )
      {
        __m128i v = _mm_loadu_si128((const __m128i *)(const void *)(in+i));
        _mm_storeu_si128((__m128i *)(void *)(out+written),v);
        unsigned int mask = JSONEscapeMask16(v);
        if (mask!=0) { unsigned int k=(unsigned int) __builtin_ctz(mask); i+=k; written+=k; goto escapeOne; }
        i+=16; written+=16;
      }
     if (i==inLength) { break; }

     /* Fewer than 16 left : when the last 16 bytes of the text all went out unchanged up to here , they are
      * loaded again and stored over their own copy , so the tail is one load and one store as well. */
     if ( (i<inLength) && (inLength>=16) && (inLength-16>=runStart) && (inLength-i<16) && (written+(inLength-i)<=outSize) )
      {
        unsigned int rest = inLength-i;
        __m128i v = _mm_loadu_si128((const __m128i *)(const void *)(in+inLength-16));
        _mm_storeu_si128((__m128i *)(void *)(out+written+rest-16),v);
        unsigned int mask = JSONEscapeMask16(v) >> (16-rest);
        if (mask==0) { written+=rest; break; }
        unsigned int k=(unsigned int) __builtin_ctz(mask); i+=k; written+=k; goto escapeOne;
      }
#endif

     /* 8 to 15 bytes left that need no escaping ( a short name , say ) : two eight byte copies that overlap. */
     if ( (inLength-i>=8) && (inLength-i<16) && (written+(inLength-i)<=outSize) &&
          (!JSONEscapeNeededIn8(in+i)) && (!JSONEscapeNeededIn8(in+inLength-8)) )
      {
        unsigned int rest = inLength-i;
        uint64_t head,tail;
        memcpy(&head,in+i,8); memcpy(&tail,in+inLength-8,8);
        memcpy(out+written,&head,8); memcpy(out+written+rest-8,&tail,8);
        written+=rest;
        break;
      }

     unsigned int run=i;
     while ( (run+8<=inLength) && (!JSONEscapeNeededIn8(in+run)) ) { run+=8; }
     while (run<inLength)
      {
        unsigned char c = (unsigned char) in[run];
        if ( (c=='"') || (c=='\\') || (c<0x20) ) { break; }
        ++run;
      }

     if (run>i)
      {
        if (written+(run-i)>outSize) { return 0; }
        memcpy(out+written,in+i,run-i);
        written+=run-i;
        i=run;
        if (i==inLength) { break; }
      }

#if defined(__SSE2__)
     escapeOne:
#endif
     ;
     unsigned char c = (unsigned char) in[i++];
#if defined(__SSE2__)
     runStart=i;
#endif
     switch (c)
      {
        case '"'  : if (written+2>outSize) { return 0; } out[written++]='\\'; out[written++]='"';  break;
        case '\\' : if (written+2>outSize) { return 0; } out[written++]='\\'; out[written++]='\\'; break;
        case '\b' : if (written+2>outSize) { return 0; } out[written++]='\\'; out[written++]='b';  break;
        case '\f' : if (written+2>outSize) { return 0; } out[written++]='\\'; out[written++]='f';  break;
        case '\n' : if (written+2>outSize) { return 0; } out[written++]='\\'; out[written++]='n';  break;
        case '\r' : if (written+2>outSize) { return 0; } out[written++]='\\'; out[written++]='r';  break;
        case '\t' : if (written+2>outSize) { return 0; } out[written++]='\\'; out[written++]='t';  break;
        default   :
          if (written+6>outSize) { return 0; }
          out[written++]='\\'; out[written++]='u'; out[written++]='0'; out[written++]='0';
          out[written++]=hex[(c>>4) & 0xF];
          out[written++]=hex[c & 0xF];
        break;
      };
   }

  return written;
}
