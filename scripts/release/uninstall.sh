#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Removes Boto VR (what Frametanium runs): boto-vr-uninstall --yes, from the folder this script is in,
# so it works when ~/botovr is already gone.  The program folder of 0.9.x (~/baiji) goes too.  Your saves and settings stay;
# extra arguments such as --purge or --migrate go to boto-vr-uninstall.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
exec bash "$HERE/bin/boto-vr-uninstall" --yes "$@"
