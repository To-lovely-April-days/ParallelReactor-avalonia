// 远程控制（2026-11-29 决定记录，和 TC-2 结晶仪同一套）：不鉴权、只加密，控制权由触屏一个开关决定。
//
// - 「允许远程控制」（设置 allow_remote_control，缺省关）：关着时 TCP 上的电脑只能读，任何写命令（含停止 / 全部停止 / 暂停 /
//   /estop）一律 403 REMOTE_CONTROL_OFF；开着时同一网络里的任何电脑都能写，不要令牌、不要申请、不要租约 / 心跳。
//   开关只能在触屏上改（Unix 入口的 PATCH /settings），TCP 上永远改不了。
// - 「PC 控制中」标记 = 最近 60 s 内有写命令被**接受**（HTTP 2xx）的那台电脑（同 TC-2）；被拒的写命令不点亮它。
//   只用于显示（触屏顶栏），不给任何权限；本地触屏随时照常操作，没有「远程控制中触屏不能动」这回事。
//
// 本类只保存开关的镜像（原子量，任意线程读；权威值在设置里）和标记，不做判定以外的事。线程安全。
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

#include "cmd/cmd_source.hpp"

namespace reactor::cmd {

// 动作类别：Control = 启动 / 改设定 / 下发；Stop = 停止类；Record = 记录类；Reset = 复位（新后端没有急停复位，保留枚举）。
// 远程能不能做只看「允许远程控制」开关，不再按类别区分（停止类也一样要开关开着）；类别仍用于审计和本地守卫。
enum class ActionClass { Control, Stop, Record, Reset };
// 是否对外开放：LocalOnly = 只在触屏（Unix socket）上开放
enum class Exposure { Remote, LocalOnly };

class RemoteControl {
public:
    static constexpr int64_t kControllerWindowMs = 60 * 1000;   // 「PC 控制中」：最近一次被接受的写命令之后保持 60 s
    static constexpr const char* kMsgOff =
        "触屏上「允许远程控制」没有打开 · 电脑只能查看，不能操作（请到设备触屏「设置 → 网络」打开）";
    static constexpr const char* kMsgNotExposed = "该操作只允许在设备触屏上进行";

    struct Controller {
        std::string name;      // X-Client-Name（已清洗）；没报 = 空
        std::string address;   // 对端 IP
        int64_t last_write_wall_ms = 0;
    };

    bool allowed() const { return allowed_.load(); }
    // 设开关镜像（启动时按设置、触屏改设置之后调）。关掉时顺手清掉「PC 控制中」标记。返回是否有变化
    bool set_allowed(bool on);

    // 记一次被接受的远程写命令（wall 毫秒）
    void note_accepted_write(const std::string& name, const std::string& address, int64_t wall_ms);
    // 60 s 内最近一次被接受的写命令的来源；没有 / 已过期 → nullopt
    std::optional<Controller> controller(int64_t now_wall_ms) const;
    void clear_controller();

private:
    std::atomic<bool> allowed_{false};
    mutable std::mutex mu_;
    std::optional<Controller> last_;
};

}  // namespace reactor::cmd
