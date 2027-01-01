#ifndef RCU_STEMS010_H
#define RCU_STEMS010_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Exactly four globally shared, aligned source buffers. No pad state. */
enum {RCU_STEM_VOCALS=0,RCU_STEM_OTHER=1,RCU_STEM_BASS=2,RCU_STEM_DRUMS=3};
typedef struct RcuStems010 RcuStems010;
typedef int (*RcuStemCancel010)(void *context);
typedef void (*RcuStemProgress010)(void *context,float progress);
/* OFFLINE ONLY. Max60s/128MiB result, one model-inference job per DSO.
 * status:0success,-1invalid,-2RAM,-3model,-4cancelled,-5engine busy. */
RcuStems010 *rcu_stems010_separate(const float *stereo,size_t frames,unsigned rate,
 const char *model,RcuStemCancel010 cancel,RcuStemProgress010 progress,void *context,int *status);
void rcu_stems010_destroy(RcuStems010 *set);
const float *rcu_stems010_source(const RcuStems010 *set,unsigned stem);
size_t rcu_stems010_frames(const RcuStems010 *set);
size_t rcu_stems010_bytes(const RcuStems010 *set);
unsigned rcu_stems010_rate(const RcuStems010 *set);
/* Optional local cache, offline only. A miss never substitutes fabricated audio. */
unsigned long long rcu_stems010_identity(const float *pcm,size_t frames,unsigned rate);
RcuStems010 *rcu_stems010_cache_load(const char *path,unsigned long long identity,size_t frames,unsigned rate,RcuStemCancel010 cancel,void *context);
int rcu_stems010_cache_save(const char *path,unsigned long long identity,const RcuStems010 *set,RcuStemCancel010 cancel,void *context);
/* Global gain policy: ON gates SOLO; multiple SOLOs are summed. */
void rcu_stems010_gains(unsigned on,unsigned solo,const float levels[4],float gains[4]);
#ifdef __cplusplus
}
#endif
#endif
