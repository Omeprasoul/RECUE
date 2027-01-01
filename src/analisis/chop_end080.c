#include "chop_end080.h"
#include <math.h>
float rcu_chop_end080(unsigned pad,unsigned mode,const float starts[16],float manual_end,unsigned assigned_mask)
{
 if(pad>=16 || !starts)return 1;
 if(mode==RCU_END_MANUAL || mode>RCU_END_NEXT)
  return isfinite(manual_end)?(manual_end<0?0:manual_end>1?1:manual_end):1;
 if(mode==RCU_END_EOF)return 1;
 float start=starts[pad],end=1;
 if(!isfinite(start))return end;
 for(unsigned i=0;i<16;i++)if(i!=pad && (assigned_mask&(1u<<i)) &&
    isfinite(starts[i]) && starts[i]>start && starts[i]<end)end=starts[i];
 return end;
}
