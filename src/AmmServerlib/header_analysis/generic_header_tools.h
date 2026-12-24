/** @file generic_header_tools.h
* @brief Tools to process POST requests
* @author Ammar Qammaz (AmmarkoV)
* @bug POST header analysis is not fully implemented yet
*/

#ifndef GENERICHEADERTOOLSS_H_INCLUDED
#define GENERICHEADERTOOLSS_H_INCLUDED

#include "../AmmServerlib.h"

#ifdef __cplusplus
extern "C" {
#endif

int clearHeader(struct HTTPHeader * hdr);

/**
* @brief Strict check of a complete request header block ( request line , fields and the final blank line )
* @ingroup HTTPanalysis
* @param Pointer to the header block , only read
* @param Length of the header block , including its blank line
* @retval 1=Every field line is "name:value" ,0=Has a folded line , a line without a colon , whitespace before the colon or a lone CR */
int HTTPHeaderBlockIsWellFormed(const char * header,unsigned int length);


/**
* @brief Ask if a header is a HEAD request, detected by the first four consecutive bytes being H E A D
* @ingroup HTTPanalysis
* @param Pointer to incoming request (streaming) string
* @param Length of incoming string
* @retval 1=HEAD,0=Not HEAD request*/
int HTTPHeaderIsHEAD(char * request , unsigned int requestLength);

/**
* @brief Ask if a header is a POST request, detected by the first four consecutive bytes being P O S T
* @ingroup HTTPanalysis
* @param Pointer to incoming request (streaming) string
* @param Length of incoming string
* @retval 1=POST,0=Not POST request*/
int HTTPHeaderIsPOST(char * request , unsigned int requestLength);

/**
* @brief Ask if a header is a GET request, detected by the first three consecutive bytes being G E T
* @ingroup HTTPanalysis
* @param Pointer to incoming request (streaming) string
* @param Length of incoming string
* @retval 1=GET,0=Not GET request*/
int HTTPHeaderIsGET(char * request , unsigned int requestLength);


unsigned int _calculateRemainingDataLength(char * baseAddress,unsigned int baseAddressMemoryLength , char * whereWeAre);

int recalculateHeaderFieldsBasedOnANewBaseAddress(char * oldbaseaddress,struct HTTPTransaction * transaction);
int growHeader(struct HTTPTransaction * transaction);


int keepAnalyzingHTTPHeader(struct AmmServer_Instance * instance,struct HTTPTransaction * transaction);

/**
* @brief Ask if a header is complete inside an incoming request , detected by four consecutive bytes CR LF CR LF that mark the end of a header
* @ingroup HTTPanalysis
* @param Pointer to incoming request (streaming) string
* @param Where to stop searching ( 0 means everything )
* @param Length of incoming string
* @param Output pointer to length of http header
* @retval 1=Complete,0=Incomplete*/
int HTTPHeaderScanForHeaderEndFromEnd(char * request,unsigned int dontSearchBefore,unsigned int request_length,unsigned int *thisScanResult);

int HTTPRequestIsComplete(struct AmmServer_Instance * instance,struct HTTPTransaction * transaction);

/**
* @brief Where a request ends , only valid after HTTPRequestIsComplete() returned 1 and before its chunked body is decoded
* @ingroup HTTPanalysis
* @param The request
* @retval Bytes of headerRAW that belong to the request ( header + body ) , anything after them is the next request*/
unsigned int HTTPRequestLength(const struct HTTPHeader * request);

#ifdef __cplusplus
}
#endif

#endif // POSTHEADERS_H_INCLUDED
