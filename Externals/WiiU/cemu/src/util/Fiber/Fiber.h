#pragma once

#if defined(__ANDROID__) // no ucontext
#include "FiberFContext.h"
#elif BOOST_OS_WINDOWS
#include "FiberWin.h"
#else
#include "FiberUContext.h"
#endif
