#pragma once

#include <functional>
#include <string>

namespace i3tv {

std::string get_ctl_socket_path();
std::string get_ctl_lock_path();

class CtlServer {
public:
    using Handler = std::function<std::string(const std::string&)>;

    CtlServer() = default;
    ~CtlServer();

    CtlServer(const CtlServer&) = delete;
    CtlServer& operator=(const CtlServer&) = delete;

    bool start(Handler handler);
    void stop();

private:
    int lock_fd_ = -1;
    int listen_fd_ = -1;
    unsigned int watch_id_ = 0;
    std::string sock_path_;
    Handler handler_;

    static int on_readable(int fd, int condition, void* user_data);
};

bool send_ctl_command(const std::string& cmd, std::string& reply);

}  // namespace i3tv
