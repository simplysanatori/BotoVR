// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// OnlineLibrary's HTTP, through Common::HttpRequest. Calls block: never on the host, GPU or XR
// pacing thread.

#pragma once

#include <string_view>

#include "OnlineLibrary/Common.h"

namespace UICommon
{
// Addresses are not logged: the server may be the player's own.
OnlineLibrary::HttpResponse OnlineRequest(const OnlineLibrary::HttpRequest& request);

// A name or address of a Tailscale network ("pc.tail1234.ts.net", "100.100.1.2"), with or without
// what is around it in an address. Where Tailscale has no network device of its own (the Steam
// Frame's), such a server is reached through its proxy on this machine.
bool IsTailnetAddress(std::string_view address);
}  // namespace UICommon
