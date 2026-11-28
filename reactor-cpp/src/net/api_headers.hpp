// 接口的自定义 HTTP 头与前缀。C#: Contracts/ParallelReactor.Contracts/Api/ApiHeaders.cs（PC 客户端共用，逐字照抄）。
#pragma once

namespace reactor::net::headers {

inline constexpr const char* kIdempotency = "Idempotency-Key";        // 幂等键（≤ 128 字符）
// 客户端自报名字（可选，只用于显示 / 审计，不给任何权限；2026-11-29）：UTF-8 按 RFC 3986 百分号编码（中文、「·」都要编码），
// 也收纯 ASCII 原文。设备端解码后去掉控制 / 格式字符、空白折叠，截到 64 个字符。WS 也可以用查询参数 ?client=（同样编码）。
// X-Control-Lease / X-Control-Request-Key 已随控制租约一起删除。
inline constexpr const char* kClientName = "X-Client-Name";
inline constexpr const char* kClientNameQuery = "client";
inline constexpr const char* kIdempotentReplay = "Idempotent-Replay"; // 响应头：同键重放时为 "true"
inline constexpr const char* kClientVersion = "X-Client-Version";     // 客户端自报版本（可选）
inline constexpr const char* kPrefix = "/api/v1";
inline constexpr const char* kWsPath = "/api/v1/ws";

}  // namespace reactor::net::headers
