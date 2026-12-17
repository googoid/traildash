#include "version.h"

#ifndef FW_VERSION
#define FW_VERSION "dev"   // built without tools/version.py (host tests, preview)
#endif

const char FW_VERSION_STR[] = FW_VERSION;
