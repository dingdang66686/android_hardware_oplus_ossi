/* glibc has a field called __unused in pthread_mutex_t. */
#include <pthread.h>
#define __unused __attribute__((unused))
#define __INTRODUCED_IN(x)
