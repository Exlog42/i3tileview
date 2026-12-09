#include "i3_ipc.hpp"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace i3tv {
namespace {

constexpr char kI3Magic[6] = {'i', '3', '-', 'i', 'p', 'c'};
constexpr size_t kHeaderSize = 14;  // 6 magic + 4 len + 4 type

std::string trim_newline(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == '\0')) {
        s.pop_back();
    }
    return s;
}

int open_unix_socket(const std::string& path) {
    if (path.empty() || path.size() >= sizeof(sockaddr_un::sun_path)) {
        return -1;
    }
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), path.size());
    addr.sun_path[path.size()] = '\0';

    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

bool write_all(int fd, const uint8_t* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = ::send(fd, data + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool read_exact(int fd, uint8_t* data, size_t len) {
    size_t got = 0;
    while (got < len) {
        ssize_t n = ::recv(fd, data + got, len - got, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        got += static_cast<size_t>(n);
    }
    return true;
}

std::vector<uint8_t> encode_frame(uint32_t type, const std::string& payload) {
    std::vector<uint8_t> buf(kHeaderSize + payload.size());
    std::memcpy(buf.data(), kI3Magic, sizeof(kI3Magic));
    uint32_t len = static_cast<uint32_t>(payload.size());
    std::memcpy(buf.data() + 6, &len, sizeof(len));
    std::memcpy(buf.data() + 10, &type, sizeof(type));
    if (!payload.empty()) {
        std::memcpy(buf.data() + kHeaderSize, payload.data(), payload.size());
    }
    return buf;
}

}  // namespace

std::string discover_i3_socket() {
    if (const char* env = std::getenv("I3SOCK"); env && *env) {
        return env;
    }

    // Try reading I3_SOCKET_PATH from X11 root window
    if (Display* dpy = XOpenDisplay(nullptr)) {
        Atom prop = XInternAtom(dpy, "I3_SOCKET_PATH", True);
        if (prop != None) {
            Atom actual_type = None;
            int actual_format = 0;
            unsigned long nitems = 0;
            unsigned long bytes_after = 0;
            unsigned char* data = nullptr;
            if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), prop, 0, 1024, False,
                                   AnyPropertyType, &actual_type, &actual_format,
                                   &nitems, &bytes_after, &data) == Success &&
                data) {
                std::string res(reinterpret_cast<char*>(data), nitems);
                XFree(data);
                XCloseDisplay(dpy);
                res = trim_newline(res);
                if (!res.empty()) return res;
            }
        }
        XCloseDisplay(dpy);
    }

    // Fallback: i3 --get-socketpath
    if (FILE* fp = ::popen("i3 --get-socketpath 2>/dev/null", "r")) {
        char buf[512];
        std::string res;
        if (std::fgets(buf, sizeof(buf), fp)) {
            res = trim_newline(buf);
        }
        ::pclose(fp);
        if (!res.empty()) return res;
    }
    return "";
}

I3Client::~I3Client() {
    disconnect();
}

bool I3Client::connect() {
    disconnect();
    if (socket_path_.empty()) {
        socket_path_ = discover_i3_socket();
    }
    fd_ = open_unix_socket(socket_path_);
    if (fd_ < 0) {
        // Retry discovery in case i3 restarted and changed socket path
        socket_path_ = discover_i3_socket();
        fd_ = open_unix_socket(socket_path_);
    }
    return fd_ >= 0;
}

void I3Client::disconnect() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool I3Client::send_frame(uint32_t type, const std::string& payload) {
    auto frame = encode_frame(type, payload);
    return write_all(fd_, frame.data(), frame.size());
}

bool I3Client::recv_frame(uint32_t& out_type, std::string& out_payload) {
    uint8_t hdr[kHeaderSize];
    if (!read_exact(fd_, hdr, kHeaderSize)) return false;
    if (std::memcmp(hdr, kI3Magic, sizeof(kI3Magic)) != 0) return false;

    uint32_t len = 0;
    std::memcpy(&len, hdr + 6, sizeof(len));
    std::memcpy(&out_type, hdr + 10, sizeof(out_type));
    if (len > 32 * 1024 * 1024) return false;

    out_payload.resize(len);
    if (len > 0) {
        if (!read_exact(fd_, reinterpret_cast<uint8_t*>(out_payload.data()), len)) {
            return false;
        }
    }
    return true;
}

bool I3Client::query(I3MessageType type, const std::string& payload, nlohmann::json& out) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (fd_ < 0 && !connect()) {
            return false;
        }
        uint32_t resp_type = 0;
        std::string resp_payload;
        if (send_frame(static_cast<uint32_t>(type), payload) &&
            recv_frame(resp_type, resp_payload)) {
            try {
                out = nlohmann::json::parse(resp_payload);
                return true;
            } catch (...) {
                return false;
            }
        }
        disconnect();
    }
    return false;
}

bool I3Client::run_command(const std::string& cmd, std::string* err_out) {
    nlohmann::json resp;
    if (!query(I3MessageType::RUN_COMMAND, cmd, resp)) {
        if (err_out) *err_out = "IPC query failed";
        return false;
    }
    if (!resp.is_array() || resp.empty()) {
        if (err_out) *err_out = "Empty IPC command response";
        return false;
    }
    for (const auto& item : resp) {
        bool ok = item.contains("success") && item["success"].is_boolean() &&
                  item["success"].get<bool>();
        if (!ok) {
            if (err_out && item.contains("error") && item["error"].is_string()) {
                *err_out = item["error"].get<std::string>();
            }
            return false;
        }
    }
    return true;
}

bool I3Client::fetch_snapshot(DesktopSnapshot& out, uint32_t exclude_xid) {
    nlohmann::json tree;
    nlohmann::json workspaces;
    nlohmann::json outputs;
    if (!query(I3MessageType::GET_TREE, "", tree)) return false;
    if (!query(I3MessageType::GET_WORKSPACES, "", workspaces)) return false;
    if (!query(I3MessageType::GET_OUTPUTS, "", outputs)) return false;
    out = parse_i3_snapshot(tree, workspaces, outputs, exclude_xid);
    return true;
}

I3EventStream::~I3EventStream() {
    disconnect();
}

bool I3EventStream::connect_and_subscribe() {
    disconnect();
    std::string path = discover_i3_socket();
    fd_ = open_unix_socket(path);
    if (fd_ < 0) return false;

    std::string sub = R"(["window","workspace","output","shutdown"])";
    auto frame = encode_frame(static_cast<uint32_t>(I3MessageType::SUBSCRIBE), sub);
    if (!write_all(fd_, frame.data(), frame.size())) {
        disconnect();
        return false;
    }

    // Read subscribe acknowledgement synchronously before switching to non-blocking
    uint8_t hdr[kHeaderSize];
    if (!read_exact(fd_, hdr, kHeaderSize) ||
        std::memcmp(hdr, kI3Magic, sizeof(kI3Magic)) != 0) {
        disconnect();
        return false;
    }
    uint32_t len = 0;
    std::memcpy(&len, hdr + 6, sizeof(len));
    if (len > 1024 * 1024) {
        disconnect();
        return false;
    }
    std::string ack(len, '\0');
    if (len > 0 && !read_exact(fd_, reinterpret_cast<uint8_t*>(ack.data()), len)) {
        disconnect();
        return false;
    }
    try {
        auto j = nlohmann::json::parse(ack);
        if (!j.value("success", false)) {
            disconnect();
            return false;
        }
    } catch (...) {
        disconnect();
        return false;
    }

    int flags = ::fcntl(fd_, F_GETFL, 0);
    if (flags >= 0) {
        ::fcntl(fd_, F_SETFL, flags | O_NONBLOCK);
    }
    rx_buf_.clear();
    return true;
}

void I3EventStream::disconnect() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    rx_buf_.clear();
}

bool I3EventStream::read_pending_events(std::vector<I3Event>& out_events) {
    out_events.clear();
    if (fd_ < 0) return false;

    uint8_t tmp[8192];
    while (true) {
        ssize_t n = ::recv(fd_, tmp, sizeof(tmp), 0);
        if (n > 0) {
            rx_buf_.insert(rx_buf_.end(), tmp, tmp + n);
        } else if (n == 0) {
            return false;
        } else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            return false;
        }
    }

    size_t offset = 0;
    while (rx_buf_.size() - offset >= kHeaderSize) {
        const uint8_t* p = rx_buf_.data() + offset;
        if (std::memcmp(p, kI3Magic, sizeof(kI3Magic)) != 0) {
            return false;
        }
        uint32_t len = 0;
        uint32_t type = 0;
        std::memcpy(&len, p + 6, sizeof(len));
        std::memcpy(&type, p + 10, sizeof(type));
        if (len > 16 * 1024 * 1024) {
            return false;
        }
        if (rx_buf_.size() - offset < kHeaderSize + len) {
            break;
        }

        std::string payload(reinterpret_cast<const char*>(p + kHeaderSize), len);
        offset += kHeaderSize + len;

        try {
            auto j = nlohmann::json::parse(payload);
            I3Event ev;
            ev.type = type;
            if (j.contains("change") && j["change"].is_string()) {
                ev.change = j["change"].get<std::string>();
            }
            if (j.contains("container") && j["container"].is_object()) {
                const auto& c = j["container"];
                if (c.contains("id") && c["id"].is_number()) {
                    ev.container_id = c["id"].get<int64_t>();
                }
                if (c.contains("window") && c["window"].is_number()) {
                    ev.container_xid = c["window"].get<uint32_t>();
                }
            }
            out_events.push_back(std::move(ev));
        } catch (...) {
        }
    }

    if (offset > 0) {
        rx_buf_.erase(rx_buf_.begin(), rx_buf_.begin() + static_cast<ptrdiff_t>(offset));
    }
    return true;
}

}  // namespace i3tv
