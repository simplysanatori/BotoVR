// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#pragma once

// Test-only host adapter that runs the curl command line. Not part of the library.
// POSIX only. It writes the body to a temporary file and then copies it to output_path,
// so it is not a streaming host; the library only needs the contract, not the streaming.

#include "Common.h"

namespace OnlineLibrary::TestSupport {

HttpFn MakeCurlHost();

}  // namespace OnlineLibrary::TestSupport
