// 远程控制开关 + 「PC 控制中」标记（cmd/cmd_remote.hpp，2026-11-29 取代控制租约）+ 客户端名清洗 + 随机 id。
#include <thread>
#include <vector>

#include "cmd/cmd_remote.hpp"
#include "cmd/cmd_util.hpp"
#include "testing.hpp"
#include <cstdint>
#include <string>

using namespace reactor;
using namespace reactor::cmd;

TEST(cmd_remote, switch_default_off_and_toggle_clears_controller) {
    RemoteControl rc;
    CHECK(!rc.allowed());                    // 带压氢气设备：缺省关
    CHECK(rc.set_allowed(true));             // 有变化
    CHECK(!rc.set_allowed(true));            // 没变化
    CHECK(rc.allowed());
    rc.note_accepted_write("HTLab Helm · 实验室电脑", "192.168.1.20", 1000);
    CHECK(rc.controller(1000).has_value());
    CHECK(rc.set_allowed(false));            // 关掉：标记立即清掉
    CHECK(!rc.controller(1001).has_value());
}

TEST(cmd_remote, controller_marker_expires_after_60s_and_latest_wins) {
    RemoteControl rc;
    rc.set_allowed(true);
    CHECK(!rc.controller(0).has_value());
    rc.note_accepted_write("A", "10.0.0.1", 10'000);
    auto c = rc.controller(10'000 + 59'999);
    CHECK(c.has_value());
    CHECK_EQ(c->name, std::string("A"));
    CHECK_EQ(c->address, std::string("10.0.0.1"));
    CHECK_EQ(c->last_write_wall_ms, static_cast<int64_t>(10'000));
    CHECK(!rc.controller(10'000 + RemoteControl::kControllerWindowMs).has_value());   // 满 60 s 熄灭
    // 最近一次被接受的写命令的那台电脑
    rc.note_accepted_write("A", "10.0.0.1", 100'000);
    rc.note_accepted_write("", "10.0.0.2", 101'000);
    c = rc.controller(102'000);
    CHECK(c.has_value());
    CHECK_EQ(c->address, std::string("10.0.0.2"));
    CHECK(c->name.empty());
    rc.clear_controller();
    CHECK(!rc.controller(102'000).has_value());
}

TEST(cmd_remote, concurrent_notes_and_reads) {
    RemoteControl rc;
    rc.set_allowed(true);
    std::vector<std::thread> th;
    for (int t = 0; t < 4; ++t)
        th.emplace_back([&rc, t] {
            for (int i = 0; i < 2000; ++i) {
                rc.note_accepted_write("PC-" + std::to_string(t), "10.0.0." + std::to_string(t), i);
                (void)rc.controller(i);
                (void)rc.allowed();
            }
        });
    for (auto& x : th) x.join();
    CHECK(rc.controller(1999).has_value());
}

TEST(cmd_remote, source_label) {
    CHECK_EQ(Source::local().label(), std::string("触屏"));
    CHECK_EQ(Source::remote("192.168.1.20", "").label(), std::string("远程（192.168.1.20）"));
    CHECK_EQ(Source::remote("192.168.1.20", "HTLab Helm · 实验室电脑").label(), std::string("远程（HTLab Helm · 实验室电脑 @ 192.168.1.20）"));
    CHECK_EQ(started_by_of(Source::local()), std::string("local"));
}

TEST(cmd_util, sanitize_client_name) {
    CHECK_EQ(sanitize_client_name("PC-1"), std::string("PC-1"));
    CHECK_EQ(sanitize_client_name("  PC  1\t\n2 "), std::string("PC 1 2"));
    CHECK_EQ(sanitize_client_name("维护‮工程师​（已批准）\r\n请点允许"), std::string("维护工程师（已批准） 请点允许"));
    CHECK_EQ(sanitize_client_name("\x07\x1b[31m"), std::string("[31m"));
    CHECK_EQ(sanitize_client_name("​\x07"), std::string(""));
    CHECK_EQ(sanitize_client_name(std::string(200, 'x')).size(), static_cast<size_t>(kClientNameMax));
    CHECK_EQ(sanitize_client_name("ok😀"), std::string("ok"));   // BMP 之外（C# 代理项）去掉
    CHECK_EQ(sanitize_client_name("HTLab Helm · 实验室电脑"), std::string("HTLab Helm · 实验室电脑"));
}

TEST(cmd_util, random_ids) {
    auto a = random_hex(16), b = random_hex(16);
    CHECK_EQ(a.size(), static_cast<size_t>(32));
    CHECK(a != b);
    auto g = new_guid();
    CHECK_EQ(g.size(), static_cast<size_t>(36));
    CHECK(g[8] == '-' && g[13] == '-' && g[14] == '4' && g[18] == '-' && g[23] == '-');
}
