// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#include "VideoCommon/VR/FrameUI/mouse_feed.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "Common/Logging/Log.h"
#include "Common/Thread.h"
#include "VideoCommon/VR/FrameUI/mouse_devices.h"

#if defined(__linux__) && !defined(__ANDROID__)
#define READS_MICE
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fstream>
#include <sstream>

#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace FrameXr::Input::MouseFeed {

namespace {

struct State {
    std::mutex mutex;
    MouseRaw raw;
};

State& Get() {
    static State state;
    return state;
}

#ifdef READS_MICE

/// The mice, read from their event nodes (not the window's pointer: a relative mouse needs the counts,
/// and works with no window under it). Every real mouse adds in; so does Frametop's relay mouse, but
/// only while no real mouse reports (Frametop holds the real mice with EVIOCGRAB and, paused for a VR
/// game, feeds them into its virtual mouse; when it does not hold them, the real ones report and its
/// mouse would count twice). Nothing is grabbed: the desktop keeps the mouse.
/// A keyboard's mouse interface is read too, but counts (and its clicks reach anything) only once it
/// reports motion; that is kept for the run, so a mouse that sleeps and comes back (a new event node)
/// needs no new motion. The list is read again every 2 s and when a node stops reading (unplugged, gone
/// to sleep).
class Reader {
public:
    void Start() {
        std::scoped_lock lock{mutex_};
        if (thread_.joinable()) {
            return;
        }
        stop_ = ::eventfd(0, EFD_CLOEXEC);
        if (stop_ < 0) {
            return;
        }
        thread_ = std::thread([this] { Run(); });
    }

    void Stop() {
        std::scoped_lock lock{mutex_};
        if (!thread_.joinable()) {
            return;
        }
        const uint64_t one = 1;
        [[maybe_unused]] const ssize_t written = ::write(stop_, &one, sizeof(one));
        thread_.join();
        ::close(stop_);
        stop_ = -1;
    }

    ~Reader() {
        Stop();
    }

private:
    static constexpr int kScanMs = 2000;
    static constexpr int64_t kRealMs = 500;

    struct Node {
        MouseInfo info;
        bool relay = false;
        int fd = -1;
        std::array<bool, kNumMouseButtons> buttons{};
    };

    static int64_t NowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    void Run() {
        Common::SetCurrentThreadName("Mouse");
        int64_t scanned = 0;
        rescan_ = true;
        std::vector<pollfd> wait;
        while (true) {
            const int64_t now = NowMs();
            if (rescan_ || now - scanned >= kScanMs) {
                Scan();
                scanned = now;
            }
            wait.assign(1, {stop_, POLLIN, 0});
            for (const Node& n : nodes_) {
                wait.push_back({n.fd, POLLIN, 0});
            }
            const int left = static_cast<int>(std::max<int64_t>(kScanMs - (NowMs() - scanned), 0));
            if (::poll(wait.data(), wait.size(), left) < 0 && errno != EINTR) {
                break;
            }
            if (wait[0].revents != 0) {
                break;
            }
            ReadNodes(NowMs());
        }
        for (Node& n : nodes_) {
            Close(n);
        }
        nodes_.clear();
        State& s = Get();
        std::scoped_lock lock{s.mutex};
        s.raw.present = false;
        s.raw.buttons = {};
    }

    bool Counts(const Node& n) const {
        return !n.info.companion ||
               std::find(moved_groups_.begin(), moved_groups_.end(), n.info.group) !=
                   moved_groups_.end();
    }

    void ReadNodes(int64_t now) {
        MouseRaw add, relay;
        bool real_seen = false;
        for (Node& n : nodes_) {
            input_event ev[64];
            while (n.fd >= 0) {
                const ssize_t got = ::read(n.fd, ev, sizeof(ev));
                if (got <= 0) {
                    if (got < 0 && errno == EINTR) {
                        continue;
                    }
                    if (got == 0 || errno != EAGAIN) {
                        INFO_LOG_FMT(OPENXR, "OpenXR: Mouse \"{}\" ({}) is gone", n.info.name,
                                     n.info.event);
                        Close(n); // unplugged, or a Bluetooth mouse gone to sleep
                        rescan_ = true;
                    }
                    break;
                }
                const std::size_t count = static_cast<std::size_t>(got) / sizeof(input_event);
                for (std::size_t i = 0; i < count; i++) {
                    Take(n, ev[i], n.relay ? relay : add, real_seen);
                }
            }
        }
        if (real_seen) {
            real_until_ = now + kRealMs;
        }
        const bool use_relay = now >= real_until_;
        std::array<bool, kNumMouseButtons> buttons{};
        bool present = false;
        for (const Node& n : nodes_) {
            if (n.fd < 0 || (n.relay && !use_relay) || !Counts(n)) {
                continue;
            }
            present = present || !n.relay;
            for (std::size_t b = 0; b < buttons.size(); b++) {
                buttons[b] = buttons[b] || n.buttons[b];
            }
        }
        State& s = Get();
        std::scoped_lock lock{s.mutex};
        for (const MouseRaw* from : {&add, &relay}) {
            if (from == &relay && !use_relay) {
                continue;
            }
            s.raw.x += from->x;
            s.raw.y += from->y;
            s.raw.wheel_up += from->wheel_up;
            s.raw.wheel_down += from->wheel_down;
        }
        s.raw.buttons = buttons;
        s.raw.present = present;
    }

    void Take(Node& n, const input_event& e, MouseRaw& to, bool& real_seen) {
        if (e.type == EV_SYN && e.code == SYN_DROPPED) {
            RefreshButtons(n);
            return;
        }
        if (e.type == EV_KEY && e.code >= BTN_LEFT && e.code <= BTN_EXTRA) {
            n.buttons[static_cast<std::size_t>(e.code - BTN_LEFT)] = e.value != 0;
        }
        if (!Counts(n)) {
            // A keyboard's mouse interface: its first motion makes it a mouse.
            if (e.type != EV_REL || (e.code != REL_X && e.code != REL_Y) || e.value == 0) {
                return;
            }
            moved_groups_.push_back(n.info.group);
        }
        real_seen = real_seen || (!n.relay && (e.type == EV_REL || e.type == EV_KEY));
        if (e.type != EV_REL) {
            return;
        }
        if (e.code == REL_X) {
            to.x += e.value;
        } else if (e.code == REL_Y) {
            to.y += e.value;
        } else if (e.code == REL_WHEEL) {
            to.wheel_up += std::max(e.value, 0);
            to.wheel_down += std::max(-e.value, 0);
        }
    }

    static void Close(Node& n) {
        if (n.fd >= 0) {
            ::close(n.fd);
        }
        n.fd = -1;
        n.buttons = {};
    }

    static void RefreshButtons(Node& n) {
        constexpr std::size_t kBits = 8 * sizeof(unsigned long);
        unsigned long keys[KEY_MAX / kBits + 1] = {};
        if (::ioctl(n.fd, EVIOCGKEY(sizeof(keys)), keys) >= 0) {
            for (std::size_t b = 0; b < n.buttons.size(); b++) {
                const std::size_t code = BTN_LEFT + b;
                n.buttons[b] = ((keys[code / kBits] >> (code % kBits)) & 1UL) != 0;
            }
        }
    }

    /// One line per pointer-like device whenever the list changes (names and ids only).
    void LogChanges(const std::vector<MouseCandidate>& all) {
        std::string list;
        for (const MouseCandidate& c : all) {
            list += fmt::format("\"{}\" ({} {:04x}:{:04x}, {}): {}\n", c.info.name,
                                BusName(c.info.bus), c.info.vendor, c.info.product,
                                c.info.event.empty() ? "no event node" : c.info.event,
                                MouseVerdictText(c.verdict));
        }
        if (std::exchange(logged_, list) != list) {
            INFO_LOG_FMT(OPENXR, "OpenXR: Pointer devices:\n{}", list);
        }
    }

    void Scan() {
        rescan_ = false;
        std::ifstream in("/proc/bus/input/devices");
        std::ostringstream text;
        text << in.rdbuf();
        const std::vector<MouseCandidate> all = ClassifyInputDevices(text.str());
        LogChanges(all);
        std::vector<Node> want;
        for (const MouseCandidate& c : all) {
            const bool relay = c.verdict == MouseVerdict::Relay;
            if (!c.info.event.empty() && (relay || c.verdict == MouseVerdict::Mouse ||
                                          c.verdict == MouseVerdict::Companion)) {
                want.push_back({.info = c.info, .relay = relay});
            }
        }
        const auto same = [](const Node& a, const Node& b) {
            return a.info.event == b.info.event && a.relay == b.relay && a.info.group == b.info.group;
        };
        std::vector<Node> kept;
        for (Node& n : nodes_) {
            const bool still = std::any_of(want.begin(), want.end(),
                                           [&](const Node& w) { return same(w, n); });
            if (still && n.fd >= 0) {
                kept.push_back(n);
            } else {
                Close(n);
            }
        }
        for (Node& w : want) {
            if (std::any_of(kept.begin(), kept.end(), [&](const Node& k) { return same(k, w); })) {
                continue;
            }
            const std::string path = "/dev/input/" + w.info.event;
            w.fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (w.fd < 0) {
                // Once a node, not every 2 s.
                if (std::find(failed_.begin(), failed_.end(), path) == failed_.end()) {
                    failed_.push_back(path);
                    WARN_LOG_FMT(OPENXR, "OpenXR: Cannot read the mouse {}: {}", path,
                                 std::strerror(errno));
                }
                continue;
            }
            std::erase(failed_, path);
            RefreshButtons(w);
            INFO_LOG_FMT(OPENXR, "OpenXR: Reading the mouse {} \"{}\"{}", path, w.info.name,
                         w.relay     ? " (Frametop's relay)"
                         : Counts(w) ? ""
                                     : " (waiting for it to move)");
            kept.push_back(w);
        }
        nodes_ = std::move(kept);
        ReadNodes(NowMs());
    }

    std::mutex mutex_;
    std::thread thread_;
    int stop_ = -1;

    // The thread's.
    std::vector<Node> nodes_;
    std::vector<std::string> moved_groups_;
    std::vector<std::string> failed_;
    std::string logged_;
    bool rescan_ = false;
    int64_t real_until_ = 0;
};

Reader& TheReader() {
    Get(); // made first, so gone last
    static Reader reader;
    return reader;
}
#endif

} // namespace

void Start() {
#ifdef READS_MICE
    TheReader().Start();
#endif
}

void Stop() {
#ifdef READS_MICE
    TheReader().Stop();
#endif
}

MouseRaw Read() {
    State& s = Get();
    std::scoped_lock lock{s.mutex};
    return s.raw;
}

} // namespace FrameXr::Input::MouseFeed
