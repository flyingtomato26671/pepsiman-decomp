/* psyz's rand.h declares srand(u_long), which clashes with libc. */
#ifndef NDS_COMPAT_RAND_H
#define NDS_COMPAT_RAND_H
#define RAND_MAX 0x7FFF
int rand(void);
void srand(unsigned int seed);
#endif
