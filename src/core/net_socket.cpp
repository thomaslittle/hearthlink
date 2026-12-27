#include "core/net_socket.hpp"

#include <cstring>
#include <mutex>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace hearthlink {

namespace {
#ifdef _WIN32
constexpr uintptr_t kInvalidSock = static_cast<uintptr_t>(INVALID_SOCKET);
#else
constexpr int kInvalidSock = -1;
#endif
} // namespace

void ensure_networking_initialized() {
#ifdef _WIN32
    static std::once_flag flag;
    std::call_once(flag, []() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    });
#endif
}

uint16_t find_free_loopback_port() {
    ensure_networking_initialized();
#ifdef _WIN32
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        return 0;
    }
#else
    int s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) {
        return 0;
    }
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;

    uint16_t port = 0;
    if (::bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0) {
#ifdef _WIN32
        int len = sizeof(addr);
#else
        socklen_t len = sizeof(addr);
#endif
        if (::getsockname(s, reinterpret_cast<sockaddr *>(&addr), &len) == 0) {
            port = ntohs(addr.sin_port);
        }
    }
#ifdef _WIN32
    ::closesocket(s);
#else
    ::close(s);
#endif
    return port;
}

TcpSocket::~TcpSocket() {
    shutdown_and_close();
}

TcpSocket::TcpSocket(TcpSocket &&other) noexcept : sock_(other.sock_) {
    other.sock_ = kInvalidSock;
}

TcpSocket &TcpSocket::operator=(TcpSocket &&other) noexcept {
    if (this != &other) {
        shutdown_and_close();
        sock_ = other.sock_;
        other.sock_ = kInvalidSock;
    }
    return *this;
}

bool TcpSocket::is_open() const {
    return sock_ != kInvalidSock;
}

bool TcpSocket::connect_loopback(uint16_t port, int timeout_ms) {
    ensure_networking_initialized();
    shutdown_and_close();

#ifdef _WIN32
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        return false;
    }
    u_long nonblock = 1;
    ioctlsocket(s, FIONBIO, &nonblock);
#else
    int s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) {
        return false;
    }
    int flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, flags | O_NONBLOCK);
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);

    int rc = ::connect(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
    bool connected = (rc == 0);
    if (!connected) {
#ifdef _WIN32
        const int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS) {
#else
        if (errno == EINPROGRESS) {
#endif
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            timeval tv{};
            tv.tv_sec = timeout_ms / 1000;
            tv.tv_usec = (timeout_ms % 1000) * 1000;
            const int sel = ::select(static_cast<int>(s) + 1, nullptr, &wfds, nullptr, &tv);
            if (sel > 0) {
                int so_err = 0;
#ifdef _WIN32
                int err_len = sizeof(so_err);
                getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&so_err), &err_len);
#else
                socklen_t err_len = sizeof(so_err);
                getsockopt(s, SOL_SOCKET, SO_ERROR, &so_err, &err_len);
#endif
                connected = (so_err == 0);
            }
        }
    }

    if (!connected) {
#ifdef _WIN32
        ::closesocket(s);
#else
        ::close(s);
#endif
        return false;
    }

#ifdef _WIN32
    nonblock = 0;
    ioctlsocket(s, FIONBIO, &nonblock);
    int nodelay = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nodelay), sizeof(nodelay));
    int keepalive = 1;
    setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char *>(&keepalive), sizeof(keepalive));
    sock_ = static_cast<uintptr_t>(s);
#else
    fcntl(s, F_SETFL, flags);
    int nodelay = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    int keepalive = 1;
    setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive));
    sock_ = s;
#endif
    return true;
}

bool TcpSocket::set_recv_timeout(int timeout_ms) {
    if (!is_open()) {
        return false;
    }
#ifdef _WIN32
    DWORD tv = static_cast<DWORD>(timeout_ms);
    return setsockopt(static_cast<SOCKET>(sock_), SOL_SOCKET, SO_RCVTIMEO,
                      reinterpret_cast<const char *>(&tv), sizeof(tv)) == 0;
#else
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    return setsockopt(sock_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0;
#endif
}

bool TcpSocket::set_send_timeout(int timeout_ms) {
    if (!is_open()) {
        return false;
    }
#ifdef _WIN32
    DWORD tv = static_cast<DWORD>(timeout_ms);
    return setsockopt(static_cast<SOCKET>(sock_), SOL_SOCKET, SO_SNDTIMEO,
                      reinterpret_cast<const char *>(&tv), sizeof(tv)) == 0;
#else
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    return setsockopt(sock_, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0;
#endif
}

bool TcpSocket::read_exact(uint8_t *buf, size_t len) {
    if (!is_open()) {
        return false;
    }
    size_t got = 0;
    while (got < len) {
#ifdef _WIN32
        const int chunk = static_cast<int>(len - got > 0x40000000u ? 0x40000000u : (len - got));
        const int n = ::recv(static_cast<SOCKET>(sock_), reinterpret_cast<char *>(buf + got), chunk, 0);
        if (n <= 0) {
            return false;
        }
        got += static_cast<size_t>(n);
#else
        const ssize_t n = ::recv(sock_, buf + got, len - got, 0);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        got += static_cast<size_t>(n);
#endif
    }
    return true;
}

bool TcpSocket::read_exact_idle_safe(uint8_t *buf, size_t len, const std::atomic<bool> &stop_flag,
                                     const std::function<bool()> &keep_alive, int poll_ms) {
    if (!is_open()) {
        return false;
    }
    size_t got = 0;
    while (got < len) {
        if (stop_flag.load()) {
            return false;
        }
#ifdef _WIN32
        SOCKET s = static_cast<SOCKET>(sock_);
        if (s == INVALID_SOCKET) {
            return false;
        }
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        timeval tv{};
        tv.tv_sec = poll_ms / 1000;
        tv.tv_usec = (poll_ms % 1000) * 1000;
        const int sel = ::select(0, &rfds, nullptr, nullptr, &tv);
        if (sel == 0) {
            if (keep_alive && !keep_alive()) {
                return false;
            }
            continue;
        }
        if (sel < 0) {
            return false;
        }
        const int chunk = static_cast<int>(len - got > 0x40000000u ? 0x40000000u : (len - got));
        const int n = ::recv(s, reinterpret_cast<char *>(buf + got), chunk, 0);
        if (n <= 0) {
            return false;
        }
        got += static_cast<size_t>(n);
#else
        int s = sock_;
        if (s < 0) {
            return false;
        }
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        timeval tv{};
        tv.tv_sec = poll_ms / 1000;
        tv.tv_usec = (poll_ms % 1000) * 1000;
        const int sel = ::select(s + 1, &rfds, nullptr, nullptr, &tv);
        if (sel == 0) {
            if (keep_alive && !keep_alive()) {
                return false;
            }
            continue;
        }
        if (sel < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        const ssize_t n = ::recv(s, buf + got, len - got, 0);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        got += static_cast<size_t>(n);
#endif
    }
    return true;
}

bool TcpSocket::write_all(const uint8_t *buf, size_t len) {
    if (!is_open()) {
        return false;
    }
    size_t sent = 0;
    while (sent < len) {
#ifdef _WIN32
        const int chunk = static_cast<int>(len - sent > 0x40000000u ? 0x40000000u : (len - sent));
        const int n = ::send(static_cast<SOCKET>(sock_), reinterpret_cast<const char *>(buf + sent), chunk, 0);
        if (n <= 0) {
            return false;
        }
        sent += static_cast<size_t>(n);
#else
        const ssize_t n = ::send(sock_, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        sent += static_cast<size_t>(n);
#endif
    }
    return true;
}

void TcpSocket::shutdown_and_close() {
    if (!is_open()) {
        return;
    }
#ifdef _WIN32
    SOCKET s = static_cast<SOCKET>(sock_);
    sock_ = kInvalidSock;
    ::shutdown(s, SD_BOTH);
    ::closesocket(s);
#else
    int s = sock_;
    sock_ = kInvalidSock;
    ::shutdown(s, SHUT_RDWR);
    ::close(s);
#endif
}

} // namespace hearthlink
