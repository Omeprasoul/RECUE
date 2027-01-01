#ifndef RECUE_STEMS_RUNLOG_H
#define RECUE_STEMS_RUNLOG_H
void rc2_job_begin(void);
void rc2_engine_begin(void);
void rc2_engine_end(void);
void rc2_block_done(void);
void rc3_phase_begin(void);
void rc3_phase_end(int phase);
void rc4_write_begin(void);
void rc4_write_end(void);
void rc5_writer_times(unsigned long long io,unsigned long long wait,unsigned long long drain);
void rc5_first_region(void);
#ifdef RC_CONGA12
void rc12_g1_clock(int finish);
#endif
void rc3_stage_begin(void);
void rc3_stage_end(int stage);
void rc2_record(const char *dir,unsigned long long identity,unsigned long frames,unsigned rate,int status,int hit);
#endif
