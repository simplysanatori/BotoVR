// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>

#include "VideoCommon/VR/FrameUI/mouse_devices.h"

namespace FrameXr::Input {

namespace {

// The kernel prints a capability bitmap as unsigned longs in hex, the
// highest word first, leading zero words left out. Every kernel this runs on is 64-bit.
constexpr int kProcBitsPerWord = 64;

bool ProcBit(const std::string& words, int bit) {
    std::vector<std::string> list;
    std::istringstream in(words);
    std::string w;
    while (in >> w) {
        list.push_back(w);
    }
    const std::size_t index = static_cast<std::size_t>(bit / kProcBitsPerWord);
    if (index >= list.size()) {
        return false;
    }
    const std::string& word = list[list.size() - 1 - index];
    const unsigned long long v = std::strtoull(word.c_str(), nullptr, 16);
    return ((v >> (bit % kProcBitsPerWord)) & 1ULL) != 0;
}

// Linux's input-event-codes.h, kept here so the parser builds (and is tested) anywhere.
constexpr int kEvLed = 0x11;
constexpr int kRelX = 0x00;
constexpr int kRelY = 0x01;
constexpr int kBtnLeft = 0x110;

constexpr uint16_t kValveVendor = 0x28de;

struct ProcNode {
    MouseInfo info;
    std::string phys;
    std::string uniq;
    std::string ev, key, rel;
    bool mouse_handler = false;
};

std::vector<ProcNode> ParseProcNodes(const std::string& text) {
    std::vector<ProcNode> out;
    std::istringstream in(text);
    std::string line;
    ProcNode cur;
    bool any = false;
    const auto finish = [&] {
        if (any) {
            out.push_back(cur);
        }
        cur = {};
        any = false;
    };
    const auto value = [&line](std::size_t from) {
        std::string v = line.substr(std::min(from, line.size()));
        while (!v.empty() && (v.back() == ' ' || v.back() == '\r')) {
            v.pop_back();
        }
        return v;
    };
    while (std::getline(in, line)) {
        if (line.empty() || line == "\r") {
            finish();
            continue;
        }
        any = true;
        if (line.rfind("I:", 0) == 0) {
            unsigned bus = 0, vendor = 0, product = 0;
            const auto field = [&line](const char* key, unsigned& v) {
                const std::size_t p = line.find(key);
                if (p != std::string::npos) {
                    v = static_cast<unsigned>(std::strtoul(line.c_str() + p +
                                                           std::char_traits<char>::length(key),
                                                           nullptr, 16));
                }
            };
            field("Bus=", bus);
            field("Vendor=", vendor);
            field("Product=", product);
            cur.info.bus = static_cast<uint16_t>(bus);
            cur.info.vendor = static_cast<uint16_t>(vendor);
            cur.info.product = static_cast<uint16_t>(product);
        } else if (line.rfind("N: Name=", 0) == 0) {
            std::string name = value(8);
            if (name.size() >= 2 && name.front() == '"' && name.back() == '"') {
                name = name.substr(1, name.size() - 2);
            }
            cur.info.name = name;
        } else if (line.rfind("P: Phys=", 0) == 0) {
            cur.phys = value(8);
        } else if (line.rfind("U: Uniq=", 0) == 0) {
            cur.uniq = value(8);
        } else if (line.rfind("H: Handlers=", 0) == 0) {
            std::istringstream words(line.substr(12));
            std::string w;
            while (words >> w) {
                if (w.rfind("mouse", 0) == 0) {
                    cur.mouse_handler = true;
                } else if (w.rfind("event", 0) == 0) {
                    cur.info.event = w;
                }
            }
        } else if (line.rfind("B: EV=", 0) == 0) {
            cur.ev = value(6);
        } else if (line.rfind("B: KEY=", 0) == 0) {
            cur.key = value(7);
        } else if (line.rfind("B: REL=", 0) == 0) {
            cur.rel = value(7);
        }
    }
    finish();
    return out;
}

// The physical device a node belongs to: its bus, ids and Bluetooth address (Uniq), else its
// Phys without the interface ("usb-xhci-hcd.0-1/input1" -> "usb-xhci-hcd.0-1"). Never logged.
std::string GroupOf(const ProcNode& n) {
    std::string where = n.uniq;
    if (where.empty()) {
        where = n.phys;
        const std::size_t slash = where.rfind("/input");
        if (slash != std::string::npos) {
            where.resize(slash);
        }
    }
    char ids[32];
    std::snprintf(ids, sizeof(ids), "%04x:%04x:%04x:", n.info.bus, n.info.vendor,
                  n.info.product);
    return ids + where;
}

bool IsRelayNode(const ProcNode& n) {
    return n.info.bus == 0x06 && n.info.name.rfind("frametop virtual mouse", 0) == 0;
}

} // namespace

const char* MouseVerdictText(MouseVerdict verdict) {
    switch (verdict) {
    case MouseVerdict::Mouse:
        return "a mouse";
    case MouseVerdict::Companion:
        return "a keyboard's mouse interface: used once it moves";
    case MouseVerdict::Relay:
        return "Frametop's relay mouse";
    case MouseVerdict::Valve:
        return "ignored: Valve's own";
    case MouseVerdict::NoMotion:
        return "ignored: no relative X and Y";
    case MouseVerdict::NoButton:
        return "ignored: no left button";
    }
    return "";
}

const char* BusName(uint16_t bus) {
    switch (bus) {
    case 0x03:
        return "USB";
    case 0x05:
        return "Bluetooth";
    case 0x06:
        return "virtual";
    case 0x18:
        return "I2C";
    default:
        return "other bus";
    }
}

std::vector<MouseCandidate> ClassifyInputDevices(const std::string& text) {
    const std::vector<ProcNode> nodes = ParseProcNodes(text);
    // A group with a keyboard that has LEDs (Caps Lock): its mouse node is that keyboard's (a
    // Keychron's "Mouse" interface, for its mouse keys), not a mouse in the hand. A mouse's own
    // keyboard node (Logitech's, for its programmable buttons) has no LEDs.
    std::vector<std::string> keyboard_groups;
    for (const ProcNode& n : nodes) {
        if (ProcBit(n.ev, kEvLed)) {
            keyboard_groups.push_back(GroupOf(n));
        }
    }
    std::vector<MouseCandidate> out;
    for (const ProcNode& n : nodes) {
        const bool rel_any = !n.rel.empty() && n.rel.find_first_not_of("0 ") != std::string::npos;
        const bool rel_xy = ProcBit(n.rel, kRelX) && ProcBit(n.rel, kRelY);
        const bool left = ProcBit(n.key, kBtnLeft);
        const std::string lower = [&] {
            std::string s = n.info.name;
            std::transform(s.begin(), s.end(), s.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }();
        // Only nodes that look like a pointer at all are reported (and logged).
        if (!rel_any && !left && !n.mouse_handler && lower.find("mouse") == std::string::npos) {
            continue;
        }
        MouseCandidate c;
        c.info = n.info;
        c.info.group = GroupOf(n);
        if (IsRelayNode(n)) {
            c.verdict = rel_xy ? MouseVerdict::Relay : MouseVerdict::NoMotion;
        } else if (n.info.vendor == kValveVendor) {
            c.verdict = MouseVerdict::Valve;
        } else if (!rel_xy) {
            c.verdict = MouseVerdict::NoMotion;
        } else if (!left) {
            c.verdict = MouseVerdict::NoButton;
        } else if (std::find(keyboard_groups.begin(), keyboard_groups.end(), c.info.group) !=
                   keyboard_groups.end()) {
            c.verdict = MouseVerdict::Companion;
            c.info.companion = true;
        } else {
            c.verdict = MouseVerdict::Mouse;
        }
        out.push_back(std::move(c));
    }
    return out;
}

} // namespace FrameXr::Input
