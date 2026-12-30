// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Which of Linux's input devices are mice, from Azahar VR (gamepads.h).
namespace FrameXr::Input {

struct MouseInfo {
    std::string name;
    std::string event; ///< its event node ("event5"), "" none
    uint16_t bus = 0;
    uint16_t vendor = 0;
    uint16_t product = 0;
    /// The physical device it belongs to (bus, ids, and its Bluetooth
    /// address or USB port: never logged), and whether it is a keyboard's mouse interface.
    std::string group;
    bool companion = false;
};

/// What the input devices in /proc/bus/input/devices are to the mouse. A
/// mouse is found by what it can do, not by its handlers (a Bluetooth mouse through uhid may
/// have no mouseN): relative X and Y (B: REL) and a left button (B: KEY, BTN_LEFT), on any bus,
/// not Valve's (the Frame's and Steam's virtual devices). A keyboard's mouse interface (the node
/// of a device that also has a keyboard with LEDs: a Keychron's "Mouse", for mouse keys) is a
/// Companion: it counts as a mouse only once it reports motion. Relay: Frametop's virtual mouse, which
/// it feeds the real mice into while it holds them.
enum class MouseVerdict : uint8_t { Mouse, Companion, Relay, Valve, NoMotion, NoButton };
struct MouseCandidate {
    MouseInfo info;
    MouseVerdict verdict = MouseVerdict::Mouse;
};
/// The verdict for a log line: "a mouse", "ignored: no relative X and Y"...
const char* MouseVerdictText(MouseVerdict verdict);
/// "USB", "Bluetooth", "virtual", "I2C", "other bus".
const char* BusName(uint16_t bus);
/// Every node of the text that looks like a pointer (relative axes, a left button, a mouse
/// handler or "mouse" in its name), with its verdict, in the text's order.
std::vector<MouseCandidate> ClassifyInputDevices(const std::string& text);

} // namespace FrameXr::Input
