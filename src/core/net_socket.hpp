#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace hearthlink {

// Ensures Winsock is initialized once on Windows (no-op on POSIX).
void ensure_networking_initialized();

// Finds an available ephemeral TCP port bound on 127.0.0.1. Returns 0 on failure.
uint16_t find_free_loopback_port();

class TcpSocket {
public:
    TcpSocket() = default;
    ~TcpSocket();

    TcpSocket(const TcpSocket &) = delete;
    TcpSocket &operator=(const TcpSocket &) = delete;
    TcpSocket(TcpSocket &&other) noexcept;
    TcpSocket &operator=(TcpSocket &&other) noexcept;

    bool connect_loopback(uint16_t port, int timeout_ms = 2000);
    // timeout_ms == 0 clears any OS receive timeout (blocking indefinitely).
    bool set_recv_timeout(int timeout_ms);
    bool set_send_timeout(int timeout_ms);
    bool read_exact(uint8_t *buf, size_t len);

    // Reads exactly `len` bytes without timing out on idle/still streams.
    // Polls every `poll_ms` via select() and calls `keep_alive()` while idle; returns false
    // only on peer close (EOF), socket error, stop_flag==true, or keep_alive()==false.
    bool read_exact_idle_safe(uint8_t *buf, size_t len, const std::atomic<bool> &stop_flag,
                              const std::function<bool()> &keep_alive = {}, int poll_ms = 500);

    bool write_all(const uint8_t *buf, size_t len);
    void shutdown_and_close();
    bool is_open() const;

private:
#ifdef _WIN32
    uintptr_t sock_ = ~static_cast<uintptr_t>(0);
#else
    int sock_ = -1;
#endif
};

} // namespace hearthlink
