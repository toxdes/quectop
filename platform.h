#ifdef __APPLE__
#include "darwin/runtime.h"
#define PROGRAM_ENV env
#elif defined(_WIN32)
#include "windows/runtime.h"
#define PROGRAM_ENV env
#else
#include "linux/runtime.h"
#define PROGRAM_ENV (argv + argc + 1)
#endif
#ifndef _WIN32
#define ALIGNED_INPUT
#define HOME_NAME "HOME"
#define DATA_SUFFIX "/.local/state/" PROGRAM_NAME
#define KEYS_SUFFIX "/.config/" PROGRAM_NAME "/keys"
#define PRIVATE_HINT " (mode 600)"
#define absolute_path(p) ((p)[0] == '/')
#define path_separator(c) ((c) == '/')
#define check_replaced check
#define close_socket close_file
#define read_socket os_read
#endif
