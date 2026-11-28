// IP 地址的解析 / 规范化 / 文本化（::ffff:a.b.c.d 按 IPv4）。C#: Api/Cidr.cs 的地址部分。
// 2026-11-29 起 TCP 入口没有网段白名单（决定记录），CidrMatcher 已删除。纯函数，线程安全。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <utility>

namespace reactor::net {

// 4 或 16 字节；IPv4 映射的 IPv6 已折成 4 字节
struct IpAddr {
    std::vector<uint8_t> bytes;
    bool is_v4() const { return bytes.size() == 4; }
    bool is_loopback() const;   // 127.0.0.0/8 或 ::1
};

// 解析地址文本（"10.0.0.5"、"fd00::1"、"::ffff:1.2.3.4"、"[::1]"、带 %scope 的 v6 去掉 scope）
std::optional<IpAddr> parse_ip(const std::string& s);
// 把 sockaddr 里取出的原始 v4 / v6 字节规范化（v4-mapped → v4）
IpAddr normalize_ip(const IpAddr& ip);
std::string ip_to_string(const IpAddr& ip);

}  // namespace reactor::net
