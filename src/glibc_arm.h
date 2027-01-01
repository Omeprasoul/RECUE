/* On ARM we link against the original versions of these libm functions,
 * the same ones RE:CUE 0.5.1 uses on the MPC. It is included ahead of every
 * ARM compilation unit (-include). */
#if defined(__arm__)
__asm__(".symver sqrtf,sqrtf@GLIBC_2.4\n.symver logf,logf@GLIBC_2.4\n.symver powf,powf@GLIBC_2.4");
#elif defined(__aarch64__)
__asm__(".symver sqrtf,sqrtf@GLIBC_2.17\n.symver logf,logf@GLIBC_2.17\n.symver powf,powf@GLIBC_2.17");
#endif
