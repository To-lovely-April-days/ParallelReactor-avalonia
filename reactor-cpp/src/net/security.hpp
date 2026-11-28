// 网关：每个请求在 I/O 线程上先过这里，再进路由处理器。
// TCP（2026-11-29 起不鉴权、没有网段白名单）：前缀（404）→ 身份 = 远程 → 限流（按对端地址：读 50/s + 路由分区）。
//      写命令能不能执行由 api 层按触屏的「允许远程控制」开关判定（403 REMOTE_CONTROL_OFF），网关不管。
// Unix：对端 uid 白名单（403）→ 前缀（404）→ 身份 = 本地（admin + estop），不限流。
// C#: Api/ApiHost.cs GateAsync + AddRateLimiter。线程安全（配置可热替换）。
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "net/api_config.hpp"
#include "net/auth.hpp"
#include "net/http.hpp"
#include "net/rate_limit.hpp"
#include "net/router.hpp"

namespace reactor::net {

// 审计钩子：level = "info" / "warn" / "err"；标题和细节是给人看的中文。在 I/O 线程上调用，必须很快、不能阻塞。
using AuditFn = std::function<void(const std::string& level, const std::string& title, const std::string& detail)>;

// 接口运行统计（/device/comm 的 api 段）。C#: ApiErrors.cs ApiStats。全部原子，任意线程读。
struct ApiStats {
    std::atomic<int> clients{0};
    std::atomic<int64_t> dropped_telemetry_frames{0};
    std::atomic<int64_t> dropped_events{0};
    std::atomic<int64_t> frames_sent{0};
    std::atomic<int64_t> events_sent{0};
    std::atomic<int64_t> auth_failures{0};   // 不再增加（没有鉴权）；/device/comm 照旧给出这个字段（恒 0）
    std::atomic<int64_t> requests{0};
};

struct GateOptions {
    std::string api_prefix = "/api/v1";
    std::vector<int64_t> unix_allowed_uids;   // 空 = 不限（开发机）；部署时填 reactor-hmi 的 uid
};

class Gate {
public:
    // stats / audit 留在签名里给调用方（以前记鉴权失败用）；2026-11-29 起网关不鉴权，不再用到
    Gate(const ApiConfig& cfg, GateOptions opt, ApiStats* stats, AuditFn audit);

    struct Decision {
        std::optional<Response> reject;     // 有值 = 直接回这个响应，不进处理器
        bool close_connection = false;      // 回完断开（Unix 对端 uid 不在白名单）
        std::shared_ptr<void> download_slot;   // Download 分区占用的并发许可；响应发完才释放
    };
    // 填好 req.auth / req.rate_class；match 为路由结果（未匹配 / 405 时 route 为空）
    Decision check(Request& req, const Router::Match& m, int64_t now_ms);

    // 热替换写限流（任意线程）
    void update_config(const ApiConfig& cfg);
    int write_rate_limit() const { return write_rate_.load(); }

private:
    Decision check_tcp(Request& req, const Router::Match& m, int64_t now_ms);
    Decision check_unix(Request& req, const Router::Match& m);
    bool prefix_ok(const std::string& path) const;

    GateOptions opt_;
    std::atomic<int> write_rate_{10};
    FixedWindowLimiter read_{kReadRateLimitPerSec, 1000};
    FixedWindowLimiter write_{10, 1000};
    FixedWindowLimiter estop_{kEstopRateLimitPerSec, 1000};
    FixedWindowLimiter preflight_{kPreflightRateLimitPerSec, 1000};
    ConcurrencyLimiter downloads_{kDownloadConcurrency};
};

}  // namespace reactor::net
