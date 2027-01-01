#ifndef SHA040_H
#define SHA040_H
#include <stddef.h>
#include <stdint.h>
typedef struct{uint32_t h[8];uint64_t len;unsigned used;unsigned char buf[64];} sha40;
void sha40_init(sha40*);void sha40_update(sha40*,const void*,size_t);void sha40_final(sha40*,unsigned char[32]);
#endif
