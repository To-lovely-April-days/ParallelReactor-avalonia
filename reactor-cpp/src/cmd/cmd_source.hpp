// 命令来源：触屏（本地，Unix socket）或远程电脑（TCP，不鉴权；2026-11-29 起没有令牌）。C#: Commands/CommandSource.cs、Commands/CommandPolicy.cs
// 纯值类型，任意线程可用。
#pragma once
#include <string>

namespace reactor::cmd {

struct Source {
    enum class Kind { Local, Remote };
    Kind kind = Kind::Local;
    std::string client_id;    // 远程：对端地址（IP 文本）
    std::string client_name;  // 远程：X-Client-Name 自报的名字（已清洗，可能为空）

    static Source local() { return Source{}; }
    static Source remote(std::string address, std::string name) {
        Source s;
        s.kind = Kind::Remote;
        s.client_id = std::move(address);
        s.client_name = std::move(name);
        return s;
    }
    bool is_remote() const { return kind == Kind::Remote; }

    // 「远程（HTLab Helm · 实验室电脑 @ 192.168.1.20）」/「远程（192.168.1.20）」/「触屏」
    std::string label() const {
        if (!is_remote()) return "触屏";
        if (client_name.empty()) return "远程（" + (client_id.empty() ? std::string("未知地址") : client_id) + "）";
        if (client_id.empty() || client_id == client_name) return "远程（" + client_name + "）";
        return "远程（" + client_name + " @ " + client_id + "）";
    }
};

// 通道 / 程序的 startedBy 标签（C# OperatorCommands.StartedByOf）：触屏 "local"，远程 = label()
inline std::string started_by_of(const Source& s) { return s.is_remote() ? s.label() : "local"; }

// 严格守卫开关（C# CommandPolicy）：只对远程生效；strict_local 只给测试用（改完要恢复）
struct CommandPolicy {
    static bool strict_local;
    static bool strict(const Source& s) { return s.is_remote() || strict_local; }
};

}  // namespace reactor::cmd
