#ifdef __APPLE__
#include "darwin/runtime.h"
#define PROGRAM_ENV env
#else
#include "linux.h"
#define PROGRAM_ENV (argv + argc + 1)
#endif
