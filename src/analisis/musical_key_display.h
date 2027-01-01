#ifndef RCU_MUSICAL_KEY_DISPLAY_H
#define RCU_MUSICAL_KEY_DISPLAY_H
#include "musical_key.h"

 

typedef struct { int root, minor; } RcuKeyDisplay;
RcuKeyDisplay rcu_key_display_candidate(const RcuMusicalKey *analysis);
const char *rcu_key_display_name(const RcuMusicalKey *analysis);
#endif
