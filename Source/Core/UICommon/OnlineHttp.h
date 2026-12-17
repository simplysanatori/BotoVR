// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// OnlineLibrary's HTTP, through Common::HttpRequest. Calls block: never on the host, GPU or XR
// pacing thread.

#pragma once

#include "OnlineLibrary/Common.h"

namespace UICommon
{
// For answers in memory only (an API's JSON, a picture); a request with an output_path fails.
OnlineLibrary::HttpResponse OnlineRequest(const OnlineLibrary::HttpRequest& request);
}  // namespace UICommon
