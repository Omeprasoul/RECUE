#include "musical_key_display.h"
#include <math.h>

/* Same numerical profile data and score ordering as musical_key_v2.c. Only the
 * display acceptance policy changes; the detector and its diagnostics do not. */
static const float profiles[2][12]={
 {6.35f,2.23f,3.48f,2.33f,4.38f,4.09f,2.52f,5.19f,2.39f,3.66f,2.29f,2.88f},
 {6.33f,2.68f,3.52f,5.38f,2.60f,3.53f,2.54f,4.75f,3.98f,2.69f,3.34f,3.17f}
};

RcuKeyDisplay rcu_key_display_candidate(const RcuMusicalKey *analysis)
{
 RcuKeyDisplay result={-1,0};
 if(!analysis || !analysis->frames)return result;
 double mean=0,xx=0;float minimum=INFINITY,maximum=0;
 for(int pc=0;pc<12;pc++){
  float value=analysis->chroma[pc];
  if(!isfinite(value) || value<0)return result;
  if(value<minimum)minimum=value;
  if(value>maximum)maximum=value;
  mean+=value/12.;
 }
 if(minimum==maximum)return result; /* Reject exactly flat evidence before rounding. */
 for(int pc=0;pc<12;pc++){
  double x=analysis->chroma[pc]-mean;xx+=x*x;
 }
 if(!(xx>0))return result; /* No chromatic evidence, e.g. silence/flat vector. */
 float best=-2;
 for(int mode=0;mode<2;mode++)for(int root=0;root<12;root++){
  double profile_mean=0,xy=0,yy=0;
  for(int pc=0;pc<12;pc++)profile_mean+=profiles[mode][pc]/12.;
  for(int pc=0;pc<12;pc++){
   double x=analysis->chroma[pc]-mean;
   double y=profiles[mode][(pc-root+12)%12]-profile_mean;
   xy+=x*y;yy+=y*y;
  }
  float score=(float)(xy/sqrt(xx*yy));
  if(score>best){best=score;result.root=root;result.minor=mode;}
 }
 return result;
}

const char *rcu_key_display_name(const RcuMusicalKey *analysis)
{
 RcuKeyDisplay candidate=rcu_key_display_candidate(analysis);
 return candidate.root<0?"No Key":rcu_musical_key_name(candidate.root,candidate.minor);
}
