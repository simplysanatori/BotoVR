#pragma once

#include <boost/predef/os.h>
#include <boost/predef/platform.h>
#include <cstdint>

#if defined(BOTO_HOST) && BOOST_PLAT_ANDROID
// What Android has of its own here is for Cemu's app: files, windows and drivers through Java. The library
// is the Linux one there too. What its C library needs asks for __ANDROID__.
#undef BOOST_PLAT_ANDROID
#define BOOST_PLAT_ANDROID 0
#endif

#if BOOST_OS_WINDOWS
#include "Common/windows/platform.h"
#elif BOOST_PLAT_ANDROID
#include <byteswap.h>
#include "Common/unix/platform.h"
#elif BOOST_OS_LINUX || BOOST_OS_BSD
#if BOOST_OS_LINUX
#include <byteswap.h>
#elif BOOST_OS_BSD
#include <endian.h>
#endif
#ifndef BOTO_HOST // no windows
#include <X11/Xlib.h>
#include <X11/extensions/Xrender.h>
#include <X11/Xutil.h>
#endif
#include "Common/unix/platform.h"
#elif BOOST_OS_MACOS
#include <libkern/OSByteOrder.h>
#include "Common/unix/platform.h"
#endif
