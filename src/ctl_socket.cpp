#include "ctl_socket.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <glib-unix.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace i3tv {
namespace {

std::string sanitize_display() {
    const char* disp = std::getenv("DISPLAY");
    std::string s = (disp && *disp) ? disp : "0";
    for (char& c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_')) {
            c = '_';
        }
    }
    return s;
}

std::string runtime_dir() {
    if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && *xdg) {
        return xdg;
    }
    return "/tmp";
}

}  // namespace

std::string get_ctl_socket_path() {
    char buf[512];
    std::string dir = runtime_dir();
    std::string disp = sanitize_display();
    if (dir == "/tmp") {
        std::snprintf(buf, sizeof(buf), "/tmp/i3tileview-%u-%s.sock",
                      static_cast<unsigned>(::getuid()), disp.c_str());
    } else {
        std::snprintf(buf, sizeof(buf), "%s/i3tileview-%s.sock",
                      dir.c_str(), disp.c_str());
    }
    return buf;
}

std::string get_ctl_lock_path() {
    return get_ctl_socket_path() + ".lock";
}

CtlServer::~CtlServer() {
    stop();
}

bool CtlServer::start(Handler handler) {
    stop();
    handler_ = std::move(handler);

    std::string lock_path = get_ctl_lock_path();
    lock_fd_ = ::open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lock_fd_ < 0) return false;
    if (::flock(lock_fd_, LOCK_EX | LOCK_NB) != 0) {
        ::close(lock_fd_);
        lock_fd_ = -1;
        return false;
    }

    sock_path_ = get_ctl_socket_path();
    if (sock_path_.size() >= sizeof(sockaddr_un::sun_path)) {
        stop();
        return false;
    }
    ::unlink(sock_path_.c_str());

    listen_fd_ = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) {
        stop();
        return false;
    }

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, sock_path_.data(), sock_path_.size());
    addr.sun_path[sock_path_.size()] = '\0';

    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        stop();
        return false;
    }
    if (::listen(listen_fd_, 8) != 0) {
        stop();
        return false;
    }

    watch_id_ = g_unix_fd_add(listen_fd_, G_IO_IN,
                              reinterpret_cast<GUnixFDSourceFunc>(on_readable), this);
    return true;
}

void CtlServer::stop() {
    if (watch_id_ != 0) {
        g_source_remove(watch_id_);
        watch_id_ = 0;
    }
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    if (!sock_path_.empty()) {
        ::unlink(sock_path_.c_str());
        sock_path_.clear();
    }
    if (lock_fd_ >= 0) {
        ::flock(lock_fd_, LOCK_UN);
        ::close(lock_fd_);
        lock_fd_ = -1;
    }
}

gboolean CtlServer::on_readable(int fd, int /*condition*/, void* user_data) {
    auto* self = static_cast<CtlServer*>(user_data);
    while (true) {
        int cfd = ::accept4(fd, nullptr, nullptr, SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        char buf[256];
        ssize_t n = ::recv(cfd, buf, sizeof(buf) - 1, 0);
        if (n > 0) {
            buf[n] = '\0';
            std::string cmd(buf);
            while (!cmd.empty() && (cmd.back() == '\n' || cmd.back() == '\r' || cmd.back() == ' ')) {
                cmd.pop_back();
            }
            std::string resp = self->handler_ ? self->handler_(cmd) : "ok";
            resp.push_back('\n');
            ::send(cfd, resp.data(), resp.size(), MSG_NOSIGNAL);
        }
        ::close(cfd);
    }
    return G_SOURCE_CONTINUE;
}

bool send_ctl_command(const std::string& cmd, std::string& reply) {
    reply.clear();
    std::string path = get_ctl_socket_path();
    if (path.size() >= sizeof(sockaddr_un::sun_path)) return false;

    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), path.size());
    addr.sun_path[path.size()] = '\0';

    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return false;
    }

    std::string msg = cmd + "\n";
    ::send(fd, msg.data(), msg.size(), MSG_NOSIGNAL);

    char buf[512];
    ssize_t n = ::recv(fd, buf, sizeof(buf) - 1, 0);
    if (n > 0) {
        buf[n] = '\0';
        reply = buf;
        while (!reply.empty() && (reply.back() == '\n' || reply.back() == '\r')) {
            reply.pop_back();
        }
    }
    ::close(fd);
    return true;
}

}  // namespace i3tv
