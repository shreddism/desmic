// Included in everything on Linux for builds that should run elsewhere. Without this, they'd
// need a glibc as new as the one here, just because some functions have a newer version.
#if defined(__linux__) && defined(__x86_64__) && !defined(__ASSEMBLER__)
#define DESMIC_OLDER(name) __asm__(".symver " #name "," #name "@GLIBC_2.2.5");
DESMIC_OLDER(acosf)
DESMIC_OLDER(asinf)
DESMIC_OLDER(atan2f)
DESMIC_OLDER(cosh)
DESMIC_OLDER(fmod)
DESMIC_OLDER(fmodf)
DESMIC_OLDER(hypot)
DESMIC_OLDER(hypotf)
DESMIC_OLDER(log10f)
DESMIC_OLDER(remainder)
DESMIC_OLDER(sinh)
DESMIC_OLDER(sqrtf)
#undef DESMIC_OLDER
#endif
