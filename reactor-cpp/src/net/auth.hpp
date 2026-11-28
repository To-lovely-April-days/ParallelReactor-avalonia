// 身份：2026-11-29 起 TCP 入口不鉴权（决定记录：不要令牌、不要角色、不要网段白名单，传输照旧加密）。
// 每个请求只区分「本地」（Unix socket，触屏）和「远程」（TCP，任何电脑）；远程能不能写由 api 层按触屏的「允许远程控制」开关判定。
// 另有审计限频 KeyedThrottle。C#: Api/TokenAuth.cs 的 KeyedThrottle。所有类线程安全；时间一律由调用方传入（单调毫秒）。
#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

namespace reactor::net {

// 一次请求 / 一条 WS 连接的身份。
struct AuthContext {
    bool ok = false;      // 已过网关（no_auth 路由上也是 true：TCP 不鉴权）
    bool local = false;   // Unix socket 入口（本机触屏）：身份 = 「本地」
    std::string name;     // 本地 = "local"；远程 = "remote"（显示用的名字由 api 层从 X-Client-Name 取）

    static AuthContext denied() { return AuthContext{}; }
    static AuthContext local_identity();    // ok, local, "local"
    static AuthContext remote_identity();   // ok, 非本地, "remote"
};

// 同一键在 window 内只放行一次（审计限频）。C#: KeyedThrottle
class KeyedThrottle {
public:
    explicit KeyedThrottle(int64_t window_ms) : window_ms_(window_ms) {}
    bool allow(const std::string& key, int64_t now_ms);

private:
    int64_t window_ms_;
    std::mutex mu_;
    std::unordered_map<std::string, int64_t> last_;
};

}  // namespace reactor::net
