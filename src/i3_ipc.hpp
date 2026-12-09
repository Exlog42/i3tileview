#pragma once

#include "model.hpp"

#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace i3tv {

enum class I3MessageType : uint32_t {
    RUN_COMMAND = 0,
    GET_WORKSPACES = 1,
    SUBSCRIBE = 2,
    GET_OUTPUTS = 3,
    GET_TREE = 4,
};

struct I3Event {
    uint32_t type = 0;  // Raw i3 event type (with 0x80000000 bit)
    std::string change;
    uint32_t container_xid = 0;
    int64_t container_id = 0;
};

std::string discover_i3_socket();

class I3Client {
public:
    I3Client() = default;
    ~I3Client();

    I3Client(const I3Client&) = delete;
    I3Client& operator=(const I3Client&) = delete;

    bool connect();
    void disconnect();
    bool is_connected() const { return fd_ >= 0; }

    bool query(I3MessageType type, const std::string& payload, nlohmann::json& out);
    bool run_command(const std::string& cmd, std::string* err_out = nullptr);
    bool fetch_snapshot(DesktopSnapshot& out, uint32_t exclude_xid = 0);

private:
    int fd_ = -1;
    std::string socket_path_;

    bool send_frame(uint32_t type, const std::string& payload);
    bool recv_frame(uint32_t& out_type, std::string& out_payload);
};

class I3EventStream {
public:
    I3EventStream() = default;
    ~I3EventStream();

    I3EventStream(const I3EventStream&) = delete;
    I3EventStream& operator=(const I3EventStream&) = delete;

    bool connect_and_subscribe();
    void disconnect();
    int fd() const { return fd_; }

    // Reads any complete i3 event frames currently buffered/available.
    // Returns false if EOF / fatal socket error occurred.
    bool read_pending_events(std::vector<I3Event>& out_events);

private:
    int fd_ = -1;
    std::vector<uint8_t> rx_buf_;
};

}  // namespace i3tv
