#include "net/cidr.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>

#include <cctype>
#include <cstring>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace reactor::net {

namespace {
std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}
}  // namespace

bool IpAddr::is_loopback() const {
    if (bytes.size() == 4) return bytes[0] == 127;
    if (bytes.size() == 16) {
        for (int i = 0; i < 15; ++i)
            if (bytes[i]) return false;
        return bytes[15] == 1;
    }
    return false;
}

IpAddr normalize_ip(const IpAddr& ip) {
    if (ip.bytes.size() == 16) {
        static const uint8_t prefix[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        if (std::memcmp(ip.bytes.data(), prefix, 12) == 0)
            return IpAddr{std::vector<uint8_t>(ip.bytes.begin() + 12, ip.bytes.end())};
    }
    return ip;
}

std::optional<IpAddr> parse_ip(const std::string& raw) {
    std::string s = trim(raw);
    if (s.size() >= 2 && s.front() == '[' && s.back() == ']') s = s.substr(1, s.size() - 2);
    auto pct = s.find('%');
    if (pct != std::string::npos) s = s.substr(0, pct);
    if (s.empty()) return std::nullopt;
    in_addr a4{};
    // inet_pton 的 IPv4 只认点分四段十进制（不认 "10.1" 这类旧式写法），比 .NET 的 IPAddress.TryParse 严格；白名单里这是好事
    if (inet_pton(AF_INET, s.c_str(), &a4) == 1) {
        IpAddr ip;
        ip.bytes.resize(4);
        std::memcpy(ip.bytes.data(), &a4, 4);
        return ip;
    }
    in6_addr a6{};
    if (inet_pton(AF_INET6, s.c_str(), &a6) == 1) {
        IpAddr ip;
        ip.bytes.resize(16);
        std::memcpy(ip.bytes.data(), &a6, 16);
        return normalize_ip(ip);
    }
    return std::nullopt;
}

std::string ip_to_string(const IpAddr& ip) {
    char buf[INET6_ADDRSTRLEN] = {0};
    if (ip.bytes.size() == 4) inet_ntop(AF_INET, ip.bytes.data(), buf, sizeof buf);
    else if (ip.bytes.size() == 16) inet_ntop(AF_INET6, ip.bytes.data(), buf, sizeof buf);
    else return "-";
    return buf;
}

}  // namespace reactor::net
