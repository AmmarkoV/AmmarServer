/* Shared by the CBMC harnesses, see tests/proofs/README.md */
#include <string.h>

/* CBMC 5.95 has no model of these */
void * memchr(const void * h,int c,size_t n)
{ const unsigned char * a=h; size_t i; for (i=0; i<n; i++) { if (a[i]==(unsigned char) c) { return (void *) (a+i); } } return 0; }
void * memmem(const void * h,size_t hl,const void * n,size_t nl)
{
  const char * a=h; const char * b=n; size_t i,k;
  for (i=0; i+nl<=hl; i++) { for (k=0; (k<nl)&&(a[i+k]==b[k]); k++) { } if (k==nl) { return (void *) (a+i); } }
  return 0;
}

unsigned int nondet_uint(void);
unsigned long nondet_ulong(void);
char nondet_char(void);
#define ASSUME(c)    __CPROVER_assume(c)
#define PROVE(c,why) __CPROVER_assert(c,why)
char * strstr(const char * h,const char * n)
{
  size_t i,k;
  for (i=0; ; i++) { for (k=0; (n[k]!=0)&&(h[i+k]==n[k]); k++) { } if (n[k]==0) { return (char *) (h+i); } if (h[i]==0) { return 0; } }
}

/* A buffer of exactly N bytes with arbitrary content. INPUT places an arbitrary length <=N input at its END,
   so that a single byte read or written past the input is out of bounds and fails the proof. */
#define INPUT(name,length) \
  char name##Buffer[N]; for (unsigned int k_=0; k_<N; k_++) { name##Buffer[k_]=nondet_char(); } \
  unsigned int length=nondet_uint(); ASSUME(length<=N); char * name=name##Buffer+(N-length)

/* The same for a NUL terminated string of up to N-1 characters */
#define STRING(name,length) \
  char name##Buffer[N]; for (unsigned int k_=0; k_<N; k_++) { name##Buffer[k_]=nondet_char(); } \
  unsigned int length=nondet_uint(); ASSUME(length<N); char * name=name##Buffer+(N-1-length); \
  for (unsigned int k_=0; k_<N-1; k_++) { ASSUME( (k_<N-1-length) || (name##Buffer[k_]!=0) ); } name##Buffer[N-1]=0
