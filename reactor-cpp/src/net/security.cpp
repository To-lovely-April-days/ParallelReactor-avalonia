#include "net/security.hpp"

#include <algorithm>
#include <cctype>

#include "net/api_errors.hpp"
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace reactor::net {

Gate::Gate(const ApiConfig& cfg, GateOptions opt, ApiStats*, AuditFn)
    : opt_(std::move(opt)) {
    update_config(cfg);
}

void Gate::update_config(const ApiConfig& cfg) {
    int w = cfg.write_rate_limit_per_sec > 0 ? cfg.write_rate_limit_per_sec : 10;
    write_rate_ = w;
    write_.set_permits(w);
}

bool Gate::prefix_ok(const std::string& path) const {
    const std::string& p = opt_.api_prefix;
    if (p.empty()) return true;
    if (path.size() < p.size() || !iequals(path.substr(0, p.size()), p)) return false;
    return path.size() == p.size() || path[p.size()] == '/';
}

Gate::Decision Gate::check(Request& req, const Router::Match& m, int64_t now_ms) {
    RateClass rc = m.route ? effective_rate_class(m.route->opts.rate, req.method) : RateClass::Read;
    req.rate_class = rc;
    if (req.peer.transport == Transport::Unix) return check_unix(req, m);
    return check_tcp(req, m, now_ms);
}

Gate::Decision Gate::check_unix(Request& req, const Router::Match&) {
    Decision d;
    if (!opt_.unix_allowed_uids.empty() &&
        std::find(opt_.unix_allowed_uids.begin(), opt_.unix_allowed_uids.end(), req.peer.uid) == opt_.unix_allowed_uids.end()) {
        d.reject = Response::error(codes::kIpNotAllowed, "本机进程（uid " + std::to_string(req.peer.uid) + "）不允许连接");
        d.close_connection = true;
        return d;
    }
    if (!prefix_ok(req.path)) {
        d.reject = Response::error(codes::kNotFound, "接口前缀为 " + opt_.api_prefix);
        return d;
    }
    req.auth = AuthContext::local_identity();   // 本地：不鉴权、不限流（设计文档 §5.1）
    return d;
}

Gate::Decision Gate::check_tcp(Request& req, const Router::Match&, int64_t now_ms) {
    Decision d;
    if (!prefix_ok(req.path)) {
        d.reject = Response::error(codes::kNotFound, "接口前缀为 " + opt_.api_prefix);
        return d;
    }
    // 不鉴权（决定记录 2026-11-29）：任何电脑都能读；Authorization 头、?access_token= 一律忽略
    req.auth = AuthContext::remote_identity();
    const std::string key = "ip:" + req.peer.ip_text;

    RateClass rc = req.rate_class;
    if (rc == RateClass::None) return d;
    auto limited = [&](const std::string& msg) {
        d.reject = Response::error(codes::kRateLimited, msg);
        return d;
    };
    if (!read_.try_acquire(key, now_ms)) return limited("只读请求限 " + std::to_string(kReadRateLimitPerSec) + " 次/秒");
    switch (rc) {
        case RateClass::Write:
            if (!write_.try_acquire(key, now_ms)) return limited("写命令限 " + std::to_string(write_rate_.load()) + " 次/秒/地址");
            break;
        case RateClass::Estop:
            if (!estop_.try_acquire(key, now_ms))
                return limited("/estop 限 " + std::to_string(kEstopRateLimitPerSec) + " 次/秒/地址（单独分区，不与写命令共用）");
            break;
        case RateClass::Preflight:
            if (!preflight_.try_acquire(key, now_ms))
                return limited("/preflight 限 " + std::to_string(kPreflightRateLimitPerSec) + " 次/秒（要进 UI 线程）");
            break;
        case RateClass::Download:
            d.download_slot = downloads_.try_acquire();
            if (!d.download_slot) {
                d.reject = Response::error(codes::kDownloadBusy, "同时最多 " + std::to_string(kDownloadConcurrency) + " 个下载流");
                return d;
            }
            break;
        default:
            break;
    }
    return d;
}

}  // namespace reactor::net
