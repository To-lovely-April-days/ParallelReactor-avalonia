// 对外接口的部署参数 api.json。C#: Api/ApiConfig.cs（字段、默认值、修正规则逐条照抄）。
// 缺文件 / 损坏一律回到默认值（enabled = false）。纯逻辑，线程安全（无共享状态）。
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace reactor::net {

struct ApiConfig {
    bool enabled = false;
    std::string bind = "0.0.0.0";
    int http_port = 8080;
    // TCP 入口加密（HTTPS / WSS，自签证书 + PC 端指纹固定）。缺省开；false = 明文 HTTP / WS，只给还不会 TLS 的老 Avalonia PC 端用
    //（启动时记 warn 事件）。证书在 <配置目录>/tls/，不在这里配。
    bool tls = true;
    int https_port = 0;                   // 旧字段：只读入，不用（加密就开在 httpPort 上）
    std::optional<std::string> cert_path; // 同上（证书由设备自己生成，见 net/tls.hpp）
    // 2026-11-29 起没有 tokens / allowedCidrs / heartbeatTimeoutSec / leaseGraceSec / onRemoteLost / autoGrantRemote /
    // controlRequestTimeoutSec：TCP 上任何电脑都能连、都能读；写命令只看触屏的「允许远程控制」开关（设置，不在本文件里）。
    // 旧文件里还有这些键时照常读入其余字段，并在 warnings 里提醒删掉。
    int write_rate_limit_per_sec = 10;
    int max_clients = 4;
    std::optional<std::string> serial;

    // —— 不序列化 ——
    std::string source_path;
    bool file_found = false;
    std::vector<std::string> warnings;    // 已修正的非致命问题（启动时记 warn 事件）
    std::string source_file_name() const; // 不带目录（事件文字里用）
};

// 读取：文件不存在 → 默认值，error 为空；JSON 损坏 / 类型不对 → 默认值并给出错误文字（"api.json：…"）。
// 键名大小写不敏感，允许注释和尾逗号（C#: ApiConfigJsonContext 的选项）。
ApiConfig load_api_config(const std::string& path, std::string* error);
// 从 JSON 文本解析（测试和 load 共用）；source_name 只用于错误文字
ApiConfig parse_api_config(const std::string& text, const std::string& source_name, std::string* error);
// 叠加环境变量：PR_API=1/true → enabled；0/false → 关；PR_API_PORT=n → http_port
void apply_api_env(ApiConfig& cfg, const std::function<const char*(const char*)>& getenv_fn);

}  // namespace reactor::net
