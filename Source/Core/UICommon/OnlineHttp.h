// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// OnlineLibrary's HTTP, through Common::HttpRequest. Calls block: never on the host, GPU or XR
// pacing thread.

#pragma once

#include "OnlineLibrary/Common.h"

namespace UICommon
{
// Addresses are not logged: the server may be the player's own.
OnlineLibrary::HttpResponse OnlineRequest(const OnlineLibrary::HttpRequest& request);
}  // namespace UICommon
