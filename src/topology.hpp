#pragma once

#include "core.hpp"

#include <cerrno>
#include <linux/netlink.h>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>

namespace busb {
// A notification only invalidates the cached topology. The device identity
// and interface details always come from the next sysfs scan.
class TopologyWatch {
    int fd_{-1};
    Clock::time_point checked_{Clock::now()};

  public:
    TopologyWatch() {
        fd_ = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
        if (fd_ < 0)
            return;
        sockaddr_nl addr{};
        addr.nl_family = AF_NETLINK;
        addr.nl_groups = 1;
        if (bind(fd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0) {
            close(fd_);
            fd_ = -1;
        }
    }
    ~TopologyWatch() {
        if (fd_ >= 0)
            close(fd_);
    }
    TopologyWatch(const TopologyWatch &) = delete;
    TopologyWatch &operator=(const TopologyWatch &) = delete;

    static bool is_usb(std::string_view event) {
        using namespace std::string_view_literals;
        return event.find("\0SUBSYSTEM=usb\0"sv) != std::string_view::npos;
    }

    // Called at the normal sample interval. Collapse hotplug bursts into
    // one scan. Limit work under a device storm and recover from lost events.
    bool changed(Clock::time_point now) {
        if (fd_ < 0)
            return true;
        bool dirty = now - checked_ >= std::chrono::seconds(30);
        for (int i = 0; i < 128; ++i) {
            char data[4096];
            sockaddr_nl from{};
            socklen_t len = sizeof(from);
            auto n = recvfrom(fd_, data, sizeof(data), MSG_TRUNC, reinterpret_cast<sockaddr *>(&from), &len);
            if (n < 0) {
                if (errno != EAGAIN && errno != EWOULDBLOCK)
                    dirty = true;
                break;
            }
            if (from.nl_pid == 0 && (size_t(n) > sizeof(data) || is_usb({data, size_t(n)})))
                dirty = true;
        }
        if (dirty)
            checked_ = now;
        return dirty;
    }
};
} // namespace busb
