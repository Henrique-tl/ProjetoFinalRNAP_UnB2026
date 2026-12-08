/***************************************************************************************[ImitClient.h]
Minimal TCP client for the ImitSAT server (ImitSAT-main/integration/kissat/ImitSAT_server.py).

Protocol (one JSON object per line, '\n' terminated):
  hello : {"type":"hello","cnf_dimacs":"p cnf ...\n..."}  -> {"type":"ok"}
  decide: {"type":"decide","dyn_text":" D 5 -3 D"}         -> {"type":"decide","lit":<int>,...}

Design notes:
  - Header-only, POSIX sockets only (no JSON library): the only strings we send are DIMACS text
    and the dyn_text prefix, which contain digits, '-', spaces, 'p cnf', 'D' and newlines.
  - Uses inet_pton (not getaddrinfo) so the binary can still be linked statically.
  - Every failure (connect, send, timeout, malformed reply) is reported as "no answer"; the caller
    then keeps the solver's own decision, so the solver never depends on the server to be correct.
**************************************************************************************************/

#ifndef Glucose_ImitClient_h
#define Glucose_ImitClient_h

#include <string>
#include <cstring>
#include <cstdlib>
#include <cerrno>
#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

namespace Glucose {

class ImitClient {
public:
    ImitClient() : fd(-1), timeout_ms(30000) {}
    ~ImitClient() { close_conn(); }

    // Opens the TCP connection. Returns false on any failure.
    bool connect_to(const char* host, int port, int timeout) {
        timeout_ms = timeout;
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return false;
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));  // small messages: send immediately
        sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)port);
        if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) { close_conn(); return false; }
        if (::connect(fd, (sockaddr*)&addr, sizeof(addr)) != 0) { close_conn(); return false; }
        return true;
    }

    bool connected() const { return fd >= 0; }

    // Sends the CNF once per solver run. Returns true if the server answered {"type":"ok"}.
    bool hello(const std::string& dimacs) {
        std::string msg = "{\"type\":\"hello\",\"cnf_dimacs\":\"" + escape(dimacs) + "\"}\n";
        std::string reply;
        if (!send_all(msg) || !recv_line(reply)) { close_conn(); return false; }
        return reply.find("\"ok\"") != std::string::npos;
    }

    // Asks for the next decision literal. On success stores the signed DIMACS literal in 'lit'
    // (0 means the model declined) and returns true. Returns false on any communication error.
    bool decide(const std::string& dyn_text, int& lit) {
        std::string msg = "{\"type\":\"decide\",\"dyn_text\":\"" + escape(dyn_text) + "\"}\n";
        std::string reply;
        if (!send_all(msg) || !recv_line(reply)) { close_conn(); return false; }
        size_t p = reply.find("\"lit\":");
        if (p == std::string::npos) return false;          // e.g. {"error":"model_error",...}
        lit = (int)strtol(reply.c_str() + p + 6, NULL, 10);
        return true;
    }

    void close_conn() {
        if (fd >= 0) { ::close(fd); fd = -1; }
    }

private:
    int fd;
    int timeout_ms;

    // JSON string escaping for the characters that can appear in our messages.
    static std::string escape(const std::string& s) {
        std::string out;
        out.reserve(s.size() + 16);
        for (char c : s) {
            if (c == '\n') out += "\\n";
            else if (c == '\r') continue;
            else if (c == '"' || c == '\\') { out += '\\'; out += c; }
            else out += c;
        }
        return out;
    }

    bool send_all(const std::string& msg) {
        size_t sent = 0;
        while (sent < msg.size()) {
            ssize_t n = ::send(fd, msg.data() + sent, msg.size() - sent, MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            sent += (size_t)n;
        }
        return true;
    }

    // Reads until '\n', waiting at most timeout_ms between chunks.
    bool recv_line(std::string& line) {
        line.clear();
        char buf[4096];
        for (;;) {
            pollfd pfd;
            pfd.fd = fd; pfd.events = POLLIN; pfd.revents = 0;
            int r = ::poll(&pfd, 1, timeout_ms);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) return false;                       // timeout or poll error
            ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;                       // server closed the connection
            line.append(buf, (size_t)n);
            size_t nl = line.find('\n');
            if (nl != std::string::npos) { line.resize(nl); return true; }
        }
    }
};

}

#endif
