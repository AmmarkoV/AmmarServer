#ifndef COMPILE_H_INCLUDED
#define COMPILE_H_INCLUDED

#include "state.h"

void * compile_callback(struct AmmServer_DynamicRequest * rqst);
void * pdf_callback(struct AmmServer_DynamicRequest * rqst);

#endif // COMPILE_H_INCLUDED
