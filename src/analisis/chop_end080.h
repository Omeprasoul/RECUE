#ifndef RCU_CHOP_END080_H
#define RCU_CHOP_END080_H
/* Manual preserves historical END. Next ignores unassigned/coincident cues and
 * falls back to EOF; pad order never determines chronological order. */
enum { RCU_END_MANUAL=0,RCU_END_EOF=1,RCU_END_NEXT=2 };
float rcu_chop_end080(unsigned pad,unsigned mode,const float starts[16],float manual_end,unsigned assigned_mask);
#endif
