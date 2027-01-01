/* glibc entry points as they exist on the MPC, the same ones RE:CUE 0.5.1 uses.
 * They are not approximations: we link against the original function of the
 * old version. */
#if defined(__arm__) || defined(__aarch64__)
#if defined(__arm__)
#define ANTIGUA "GLIBC_2.4"
#else
#define ANTIGUA "GLIBC_2.17"
#endif
extern float recue_atan2f_original(float, float);
extern float recue_sqrtf_original(float);
extern unsigned long recue_strtoul_original(const char *, char **, int);
__asm__(".symver recue_atan2f_original,atan2f@" ANTIGUA "\n"
        ".symver recue_sqrtf_original,sqrtf@" ANTIGUA "\n"
        ".symver recue_strtoul_original,strtoul@" ANTIGUA);

/* The linker redirects sqrtf and atan2f here (--wrap), including those of the C++ library. */
float __wrap_atan2f(float y, float x) { return recue_atan2f_original(y, x); }
float __wrap_sqrtf(float x) { return recue_sqrtf_original(x); }

/* The statically linked C++ library asks for the C23 strtoul, which only exists
 * since glibc 2.38. It only uses it when reading the name of a random-number generator,
 * which RE:CUE never does; it is resolved with the plain old strtoul and is not exported. */
unsigned long __isoc23_strtoul(const char *texto, char **fin, int base)
{
    return recue_strtoul_original(texto, fin, base);
}
#endif
