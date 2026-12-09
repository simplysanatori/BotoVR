// Copyright Azahar for Frame contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// The window's side of Boto VR's update check (Core/SelfUpdate), after Azahar VR's update_prompt:
// when a newer version is out and no game runs, "Update Available" with Update, Open GitHub and
// Not Now. Update downloads it behind a progress box, then Boto VR closes so it can be installed.

#pragma once

class QWidget;

namespace UpdatePrompt
{
// GUI thread, once the main window is made: starts the check; its answer comes back to `window`.
void Start(QWidget* window);
}  // namespace UpdatePrompt
