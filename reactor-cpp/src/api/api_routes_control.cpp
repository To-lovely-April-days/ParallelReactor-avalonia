// 已退役的控制权端点（2026-11-29 决定记录）：控制租约整套删除——不再有申请 / 允许 / 拒绝 / 心跳 / 释放 / 切回本地、
// X-Control-Lease、onRemoteLost。电脑能不能操作只看触屏「设置 → 网络 → 允许远程控制」开关（见 cmd/cmd_remote.hpp）。
// /control 与 /control/** 的任何方法（两个入口都一样）统一回 410 GONE + 指向开关的中文说明，老 PC 端能看到明确的原因。
#include "api/api_routes.hpp"
#include "core/op_codes.hpp"
#include <string>

namespace reactor::api {

namespace {
constexpr const char* kGoneMessage =
    "控制权申请 / 租约已取消：电脑不需要申请控制权，也不需要 X-Control-Lease 和心跳。能不能操作只看设备触屏"
    "「设置 → 网络 → 允许远程控制」：开着时直接发写命令即可，关着时写命令返回 403 REMOTE_CONTROL_OFF。"
    "开关状态见 GET /settings 的 remote.allowRemoteControl 或快照的 remote.allowed";
}  // namespace

void Routes::control(ApiService&, net::Router& r) {
    const std::string P = "/api/v1";
    auto gone = [](const net::Request&) { return api_error(core::op_codes::kGone, kGoneMessage); };
    for (const char* m : {"GET", "POST", "PUT", "PATCH", "DELETE"}) {
        r.add_sync(m, P + "/control", gone);
        r.add_sync(m, P + "/control/{*rest}", gone);
    }
}

}  // namespace reactor::api
