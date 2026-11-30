// reactor-hmi：LVGL 触屏界面入口。
//
// 显示后端在编译时选：
//   REACTOR_USE_SDL=1   SDL 窗口（开发机；板子上 X11 下也能用，REACTOR_FULLSCREEN=1 全屏）
//   REACTOR_USE_X11=1   LVGL 自带的 X11 驱动
//   REACTOR_HEADLESS=1  不开窗口，渲染一帧写成 BMP（--shot 路径），用来在没有屏幕的机器上看效果
//
// 参数：
//   --width W --height H 屏幕像素。全屏版不给就用桌面分辨率（板子 1920×1080）；无屏默认 1280×800
//   --scale S            界面缩放（设计稿 1280×720 → 屏幕）；不给就按 min(宽/1280, 高/720) 算，最小 1。1920×1080 = 1.5
//   --fonts DIR          字体目录（Inter-*.ttf、NotoSansSC-*.otf）；不给就按 程序目录/fonts → /opt/reactor/fonts → 工程 assets/fonts 找
//   --lang zh|en         界面语言（默认中文）
//   --page NAME          打开哪一页（见 page_names()）；无屏预览时就是截哪一页
//   --shot out.bmp       （无屏）写出的图片
//   --shots DIR          （无屏）把所有页面各截一张，写到 DIR/<页面名>.bmp
//   --server ADDR        后台地址：unix:/run/reactord/hmi.sock（默认，也可用环境变量 REACTOR_HMI_SERVER）
//                        或 tcp://127.0.0.1:8080（开发机连 PC 入口：和电脑一样，只能看，除非触屏打开了「允许远程控制」；
//                        要 api.json 里 "tls": false，界面不会 TLS）
//   --sim                不连后台，用模拟数据源（预览截图用这个：make -C tools/preview shots 会带上）
//   --wait-ms N          （无屏 + 连后台）截图前最多等多久连上、取完数据，默认 3000
//   --touch SCRIPT       （无屏）打开页面后模拟手指，再截图。逗号分隔的动作：
//                        tX:Y 点一下；dX1:Y1:X2:Y2 按住从 1 拖到 2（不抬手）；u 抬手；wN 等 N 毫秒
//                        例：--touch t620:20,w500（点页签）；--touch d700:400:900:400,u,w1000（拖读数线、抬手 1 s 后截）
//   --fake-serve PATH [秒] 开发用假后台（罐头数据，Unix socket），另开一个 --server unix:PATH 的界面连它
//   --selftest-net       网络层自检（内置假服务器：HTTP / chunked / WS 分片 / ping / 断线重连 / 重订阅 / 动作 → 端点），然后退出
//
// 数据：默认由 net/ 连 reactord（网络线程收到推送 / REST 结果后拼成 Model，经 ModelMailbox 交给这里的
// LVGL 主循环；命令结果经 UiQueue 回到这里弹 toast）。--sim 时用模拟数据源（model/sim_source）。
#include "lvgl.h"
#include "model/actions.hpp"
#include "model/model.hpp"
#include "model/sim_source.hpp"
#include "net/backend.hpp"
#include "net/selftest.hpp"
#include "ui/app.hpp"
#include "ui/pages/common2.hpp"
#include "ui/kit/i18n.hpp"
#include "ui/kit/theme.hpp"

#if !(defined(REACTOR_HEADLESS) && REACTOR_HEADLESS) && LV_USE_SDL
#include LV_SDL_INCLUDE_PATH  // 取桌面分辨率
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <ctime>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <cstdint>
#include <utility>

using namespace reactor::hmi;

namespace {

uint32_t tick_ms() {
    using namespace std::chrono;
    static const auto t0 = steady_clock::now();
    return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now() - t0).count());
}

#if defined(REACTOR_HEADLESS) && REACTOR_HEADLESS
std::vector<uint32_t> g_fb;
int g_w = 0, g_h = 0;

void flush_cb(lv_display_t* disp, const lv_area_t* a, uint8_t* px) {
    const uint32_t* src = reinterpret_cast<const uint32_t*>(px);
    int w = lv_area_get_width(a);
    for (int y = a->y1; y <= a->y2; ++y)
        std::memcpy(&g_fb[static_cast<size_t>(y) * g_w + a->x1], src + static_cast<size_t>(y - a->y1) * w, w * 4);
    lv_display_flush_ready(disp);
}

bool write_bmp(const std::string& path) {
    FILE* fp = std::fopen(path.c_str(), "wb");
    if (!fp) return false;
    uint32_t img = static_cast<uint32_t>(g_w * g_h * 4);
    uint8_t h[54] = {'B', 'M'};
    auto put32 = [&](int off, uint32_t v) { for (int i = 0; i < 4; ++i) h[off + i] = (v >> (8 * i)) & 0xFF; };
    put32(2, 54 + img); put32(10, 54); put32(14, 40); put32(18, g_w); put32(22, static_cast<uint32_t>(-g_h));
    h[26] = 1; h[28] = 32; put32(34, img);
    std::fwrite(h, 1, 54, fp);
    std::fwrite(g_fb.data(), 1, img, fp);  // LVGL 32 位色在内存里就是 BGRA，和 BMP 一致
    std::fclose(fp);
    return true;
}
#endif

const std::vector<std::string>& page_names() {
    static const std::vector<std::string> v = {
        "main-f1", "main-f2", "plan-all", "plan-one", "chan-quick", "chan-quick-run", "chan-quick-kbd", "chan-full",
        "chan-full-curve", "chan-full-run", "alarm-page", "alarm-l1", "alarm-l2", "alarm-l3", "lang-pop", "kbd-num",
        "kbd-text", "stop-all", "abort-ask",
        // 第二批
        "prog-1", "prog-addstep", "prog-curve8", "prog-curve16", "prog-param-leak", "prog-param-exchange", "prog-param-stir",
        "prog-param-heat", "prog-param-press", "prog-param-hold", "prog-param-react", "prog-param-vent", "prog-param-end",
        "lib-mine", "lib-tpl", "prog-run", "prog-abort-ask", "prog-done", "prog-aborted",
        "leak-setup", "leak-run", "leak-result", "leak-pass",
        "curve-gas", "curve-temp", "curve-press", "curve-three", "curve-cursor", "curve-three-cursor",
        "rec-list", "rec-abort", "rec-export", "rec-files", "rec-range-export",
        "set-general", "set-params", "set-pid", "set-calib", "set-channels", "set-net", "set-net-pw", "set-comm", "set-data",
        "set-user", "set-about", "set-quit",
        // 远程控制（HTLab Helm，2026-11-29）：顶栏「… 控制中」
        "main-remote",
        // 程序暂停 / 继续（2026-11-29）
        "prog-paused", "pause-ask", "chan-quick-paused", "main-paused",
        // 快捷面板开着的格子 + 搅拌按钮开着（2026-11-30）
        "chan-quick-on",
        // 有线网口固定地址（2026-11-30）
        "set-net-wired", "set-net-wired-kbd", "set-net-wired-apply"};
    return v;
}

struct Options {
    bool sim = false;
    std::string server;
    int wait_ms = 3000;
    std::string touch;   // 无屏：截图前模拟的触摸（见文件头 --touch）
};

#if defined(REACTOR_HEADLESS) && REACTOR_HEADLESS
// 无屏模拟触摸：一个 pointer 输入设备，状态由 --touch 脚本改
struct FakeTouch { int x = 0, y = 0; bool down = false; };
FakeTouch g_touch;
void fake_touch_read(lv_indev_t*, lv_indev_data_t* d) {
    d->point.x = reactor::hmi::scale::S(g_touch.x);  // 脚本里写的是设计像素
    d->point.y = reactor::hmi::scale::S(g_touch.y);
    d->state = g_touch.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}
#endif

// 一套界面：数据源（模拟 / 后台）+ 动作 + 屏幕。成员顺序有讲究：信箱和回调队列要比 net 活得久。
struct Session {
    model::ModelMailbox mailbox;
    net::UiQueue ui;
    std::unique_ptr<model::SimSource> sim;
    std::unique_ptr<model::LoggingActions> log;
    std::unique_ptr<net::NetBackend> net;
    model::Actions* act = nullptr;
    std::unique_ptr<App> app;
    uint32_t t0 = 0;
    ~Session() {
        app.reset();
        if (net) net->stop();
    }
};

void pump(Session& s) {
    if (s.sim) {
        s.sim->step(static_cast<int64_t>(tick_ms() - s.t0));
        s.mailbox.post(s.sim->snapshot());
    }
    s.ui.drain();  // 网络线程投递回来的命令结果（toast）
    if (auto m = s.mailbox.take()) s.app->apply(std::move(m));
}

// 连后台时：模拟源的「注入某种状态」用不了，按后台当前的状态挑一个合适的通道 / 运行打开对应的页面。
// 只改界面自己的状态（选中的通道、编辑副本里选中的步骤、弹层），不向后台发任何命令。
// 后台没有对应状态（比如没有跑完的程序）时退回最接近的页面，并在 stderr 说明。
void setup_page_net(Session& s, const std::string& name) {
    App& app = *s.app;
    const model::Model& m = app.m();
    auto note = [&](const char* why) { std::fprintf(stderr, "页面 %s：%s\n", name.c_str(), why); };
    auto installed = [&](int ch) { return m.ch(ch).installed; };
    auto running = [&](int ch) { return m.ch(ch).program && m.ch(ch).program->running; };
    auto heating = [&](int ch) {
        const std::string& st = m.ch(ch).state;
        return st == "heating" || st == "wait" || st == "react" || st == "pressing" || st == "stir";
    };
    // 第一路满足条件的通道；没有返回 0
    auto first = [&](const std::function<bool(int)>& f) {
        for (int ch = 1; ch <= 8; ++ch)
            if (f(ch)) return ch;
        return 0;
    };
    auto or_ = [](int a, int b) { return a ? a : b; };
    int run_ch = first(running);
    int idle_ch = or_(first([&](int ch) { return installed(ch) && !running(ch) && !heating(ch) && !last_result(m, ch); }),
                      or_(first(installed), 1));
    int heat_ch = first([&](int ch) { return installed(ch) && !running(ch) && heating(ch); });
    auto with_result = [&](const char* state) {
        return first([&](int ch) { return m.ch(ch).program && m.ch(ch).program->state == state && last_result(m, ch); });
    };
    auto prog = [&](int sub, int ch) { app.go(PageId::Program, sub * 100 + ch); };
    auto show_tier = [&](int tier) {
        app.go(PageId::Home, 0);
        for (auto& a : m.alarms)
            if (a.dto.state == "active" && a.ext.tier == tier) { app.show_alarm(a); return; }
        for (auto& a : m.alarms)
            if (a.ext.tier == tier) { app.show_alarm(a); return; }
        note("后台没有这一级的报警，只显示主页");
    };
    static const std::vector<std::pair<std::string, std::pair<PageId, int>>> T = {
        {"main-f1", {PageId::Home, 0}}, {"main-f2", {PageId::Home, 1}}, {"plan-all", {PageId::Home, 2}},
        {"alarm-page", {PageId::Alarm, 0}}, {"curve-gas", {PageId::Curve, 0}}, {"curve-temp", {PageId::Curve, 1}},
        {"curve-press", {PageId::Curve, 2}}, {"curve-three", {PageId::Curve, 3}}, {"rec-files", {PageId::Records, 1}},
        {"set-general", {PageId::Settings, 0}}, {"set-params", {PageId::Settings, 1}}, {"set-pid", {PageId::Settings, 2}},
        {"set-calib", {PageId::Settings, 3}}, {"set-channels", {PageId::Settings, 4}}, {"set-net", {PageId::Settings, 5}},
        {"set-comm", {PageId::Settings, 6}}, {"set-data", {PageId::Settings, 7}}, {"set-user", {PageId::Settings, 8}},
        {"set-about", {PageId::Settings, 9}}};
    for (auto& e : T)
        if (e.first == name) { app.go(e.second.first, e.second.second); return; }
    if (name == "curve-cursor" || name == "curve-three-cursor") {  // 读数线 + 读数卡片（按住图时才有；这里直接放在 5 min 前）
        curve_debug_cursor(m.snap.ts - 5 * 60000LL);
        app.go(PageId::Curve, name == "curve-cursor" ? 1 : 3);
        return;
    }

    if (name == "plan-one") app.go(PageId::Home, 10 + or_(run_ch, idle_ch));
    else if (name == "chan-quick") { app.go(PageId::Home, 0); app.open_quick(idle_ch); }
    else if (name == "chan-quick-run") {
        if (!heat_ch && !run_ch) note("后台没有在加热的通道");
        app.go(PageId::Home, 0);
        app.open_quick(or_(heat_ch, or_(run_ch, idle_ch)));
    } else if (name == "chan-quick-kbd") {
        app.go(PageId::Home, 0);
        app.open_quick(idle_ch);
        const auto& c = m.ch(idle_ch);
        kit::NumSpec sp;
        sp.title = trf("%d 号 · 目标温度", idle_ch);
        sp.unit = "°C"; sp.value = model::temp_sp(c); sp.min = 35; sp.max = m.settings.limits.tempSpMaxC;
        if (!std::isnan(sp.value)) sp.last = c.tempSpC;
        sp.current = model::fmt_temp(c) + " °C";
        int ch = idle_ch;
        kit::NumPad::open(sp, [&s, ch](double v) { s.act->set_temp_sp(ch, v); });
    } else if (name == "chan-full") app.go(PageId::ChanFull, or_(first([&](int ch) { return heat_ch == ch && m.ch(ch).spMode != "curve"; }), idle_ch));
    else if (name == "chan-full-curve") {
        int ch = first([&](int k) { return m.ch(k).spMode == "curve" || (m.ch(k).profile && !running(k)); });
        if (!ch) note("后台没有曲线升温的通道");
        app.go(PageId::ChanFull, or_(ch, idle_ch));
    } else if (name == "chan-full-run") {
        if (!run_ch) note("后台没有在跑程序的通道");
        app.go(PageId::ChanFull, or_(run_ch, idle_ch));
    } else if (name == "alarm-l1") show_tier(1);
    else if (name == "alarm-l2") show_tier(2);
    else if (name == "alarm-l3") show_tier(3);
    else if (name == "lang-pop") { app.go(PageId::Home, 0); app.open_lang(); }
    else if (name == "kbd-num") {
        app.go(PageId::Home, 0);
        const auto& c = m.ch(idle_ch);
        kit::NumSpec sp;
        sp.title = trf("%d 号 · 目标温度", idle_ch);
        sp.unit = "°C"; sp.value = model::temp_sp(c); sp.min = 20; sp.max = 200; sp.decimals = 1;
        if (!std::isnan(sp.value)) sp.last = c.tempSpC;
        sp.current = model::fmt_temp(c) + " °C";
        kit::NumPad::open(sp, nullptr);
    } else if (name == "kbd-text") { app.go(PageId::Home, 0); kit::TextKbd::open(tr("给这个程序起个名字"), "", 30, nullptr); }
    else if (name == "stop-all") { app.go(PageId::Home, 0); app.stop_all_confirm(); }
    else if (name == "abort-ask" || name == "prog-abort-ask") {
        if (!run_ch) { note("后台没有在跑程序的通道"); app.go(PageId::Home, 0); return; }
        if (name == "abort-ask") app.go(PageId::Home, 0);
        else prog(0, run_ch);
        app.abort_confirm(run_ch);
    }
    // ---- 程序页 ----
    else if (name == "prog-1") prog(0, idle_ch);
    else if (name == "prog-addstep") { prog(0, idle_ch); prog_open_add_step(app, idle_ch); }
    else if (name == "prog-curve8" || name == "prog-curve16") {
        // 编辑副本里找一路有曲线升温步骤的（8 段以内 / 超过 8 段）
        prog_sync(m);
        bool want16 = name == "prog-curve16";
        int pick = 0, step = 0;
        for (int ch = 1; ch <= 8 && !pick; ++ch) {
            if (running(ch) || !installed(ch)) continue;  // 停用的路程序页不给编辑
            const auto& d = prog_edit().doc[(size_t)ch - 1];
            for (size_t k = 0; k < d.steps.size(); ++k)
                if (d.steps[k].type == "heat" && d.steps[k].code("mode") == "curve" &&
                    (want16 ? d.steps[k].segments.size() > 8 : d.steps[k].segments.size() <= 8)) {
                    pick = ch;
                    step = (int)k;
                    break;
                }
        }
        if (!pick) { note("后台没有这样的曲线升温程序，显示编辑页"); prog(0, idle_ch); return; }
        prog_edit().sel[(size_t)pick - 1] = step;
        prog_edit().seg[(size_t)pick - 1] = 0;
        prog(0, pick);
    } else if (name.rfind("prog-param-", 0) == 0) {
        // 只动界面的编辑副本：这一路没有这种步骤就在副本里插一步（不下发）
        std::string type = name.substr(11);
        prog_sync(m);
        auto& d = prog_edit().doc[(size_t)idle_ch - 1];
        int idx = -1;
        for (size_t k = 0; k < d.steps.size(); ++k)
            if (d.steps[k].type == type && idx < 0) idx = (int)k;
        if (idx < 0) {
            d.steps.insert(d.steps.empty() ? d.steps.end() : d.steps.end() - 1, model::new_step(m.x.schema, type));
            idx = d.steps.size() > 1 ? (int)d.steps.size() - 2 : 0;
        }
        prog_edit().sel[(size_t)idle_ch - 1] = idx;
        prog(0, idle_ch);
    } else if (name == "lib-mine") prog(1, idle_ch);
    else if (name == "lib-tpl") { prog_edit().lib_tpl = true; prog(1, idle_ch); }
    else if (name == "prog-run") {
        if (!run_ch) note("后台没有在跑程序的通道");
        prog(0, or_(run_ch, idle_ch));
    } else if (name == "prog-done" || name == "prog-aborted") {
        int ch = with_result(name == "prog-done" ? "completed" : "aborted");
        if (!ch && name == "prog-aborted") ch = with_result("failed");
        if (!ch) note("后台没有这样结束的程序");
        prog(0, or_(ch, idle_ch));
    } else if (name.rfind("leak-", 0) == 0) prog(2, 0);  // 泄漏测试页按后台的测试状态自己切（选择 / 运行中 / 结果）
    // ---- 记录 ----
    else if (name == "rec-list" || name == "rec-abort" || name == "rec-export") {
        std::string id;
        for (auto& r : m.x.runs)
            if (name == "rec-abort" ? r.result == "abort" : (r.result == "done" || r.result == "warn")) { id = r.id; break; }
        if (id.empty() && !m.x.runs.empty()) id = m.x.runs.front().id;
        if (id.empty()) note("后台还没有运行记录");
        records_select() = id;
        app.go(PageId::Records, 0);
        if (name == "rec-export") records_open_export(app);
    } else if (name == "rec-range-export") { app.go(PageId::Records, 1); records_open_range_export(app); }
    else if (name == "set-net-pw") { app.go(PageId::Settings, 5); settings_open_wifi_password(app, "Lab-2.4G"); }
    else if (name == "set-quit") { app.go(PageId::Settings, 0); settings_confirm_quit(app); }
    else if (name == "main-remote") {
        app.go(PageId::Home, 0);  // 顶栏按快照 remote.controller 自己挂「… 控制中」
        if (!m.snap.remote.controller) note("后台现在没有电脑在操作（60 s 内没有被接受的写命令）");
    } else if (name == "prog-paused" || name == "pause-ask" || name == "chan-quick-paused" || name == "main-paused") {
        // 联调：只看后台现在的样子（不替你暂停）；找一路暂停中的，没有就退回在跑的
        int pch = first([&](int k) { return model::program_paused(m.ch(k).program ? &*m.ch(k).program : nullptr); });
        if (!pch) note("后台没有暂停中的程序");
        int ch = or_(pch, or_(run_ch, idle_ch));
        if (name == "prog-paused") prog(0, ch);
        else if (name == "pause-ask") { prog(0, ch); app.pause_confirm(ch); }
        else if (name == "chan-quick-paused") { app.go(PageId::Home, 0); app.open_quick(ch); }
        else app.go(PageId::Home, 0);
    } else {
        app.go(PageId::Home, 0);
        if (!name.empty() && name != "main-f1") std::fprintf(stderr, "不认识的页面 %s（可用：见 --help）\n", name.c_str());
    }
}

void setup_page(Session& s, const std::string& name) {
    if (!s.sim) { setup_page_net(s, name); return; }
    App& app = *s.app;
    auto refresh = [&] { pump(s); };
    if (name == "main-f1" || name.empty()) app.go(PageId::Home, 0);
    else if (name == "main-f2") app.go(PageId::Home, 1);
    else if (name == "plan-all") app.go(PageId::Home, 2);
    else if (name == "plan-one") app.go(PageId::Home, 13);
    else if (name == "chan-quick") { app.go(PageId::Home, 0); app.open_quick(5); }
    else if (name == "chan-quick-run") { app.go(PageId::Home, 0); app.open_quick(3); }
    else if (name == "chan-quick-kbd") {
        app.go(PageId::Home, 0);
        app.open_quick(5);
        kit::NumSpec sp;
        sp.title = trf("%d 号 · 目标温度", 5);
        sp.unit = "°C"; sp.value = 80; sp.min = 35; sp.max = 200; sp.last = 80; sp.current = "25.0 °C";
        kit::NumPad::open(sp, [&s](double v) { s.act->set_temp_sp(5, v); });
    } else if (name == "chan-full") app.go(PageId::ChanFull, 5);
    else if (name == "chan-full-curve") { s.act->set_heat_mode(5, "curve"); refresh(); app.go(PageId::ChanFull, 5); }
    else if (name == "chan-full-run") app.go(PageId::ChanFull, 3);
    else if (name == "alarm-page") app.go(PageId::Alarm);
    else if (name == "alarm-l1") {
        app.go(PageId::Home, 0);
        app.show_alarm(s.sim->model().alarms.front());
    } else if (name == "alarm-l2") {
        app.go(PageId::Home, 0);
        s.sim->inject_l2();
        refresh();
        app.show_alarm(s.sim->model().alarms.front());
    } else if (name == "alarm-l3") {
        app.go(PageId::Home, 0);
        s.sim->inject_l3();
        refresh();
        app.show_alarm(s.sim->model().alarms.front());
    } else if (name == "lang-pop") { app.go(PageId::Home, 0); app.open_lang(); }
    else if (name == "kbd-num") {
        app.go(PageId::Home, 0);
        kit::NumSpec sp;
        sp.title = tr("5 号 · 第 5 步 升温 · 目标温度");
        sp.unit = "°C"; sp.value = 80; sp.min = 20; sp.max = 200; sp.decimals = 1; sp.last = 80; sp.current = "25.0 °C";
        kit::NumPad::open(sp, nullptr);
    } else if (name == "kbd-text") {
        app.go(PageId::Home, 0);
        kit::TextKbd::open(tr("给这个程序起个名字"), "加氢筛选-", 30, nullptr);
    } else if (name == "stop-all") { app.go(PageId::Home, 0); app.stop_all_confirm(); }
    else if (name == "abort-ask") { app.go(PageId::Home, 0); app.abort_confirm(3); }
    // ---- 第二批 ----
    else if (name == "prog-1") app.go(PageId::Program, 5);
    else if (name == "prog-addstep") { app.go(PageId::Program, 5); prog_open_add_step(app, 5); }
    else if (name == "prog-curve8" || name == "prog-curve16") {
        s.sim->inject_heat_curve(5, name == "prog-curve8" ? 8 : 16);
        refresh();
        prog_edit().seg[4] = name == "prog-curve8" ? 4 : 9;
        app.go(PageId::Program, 5);
    } else if (name.rfind("prog-param-", 0) == 0) {
        std::string type = name.substr(11);
        prog_sync(s.sim->model());
        auto& d = prog_edit().doc[4];
        int idx = -1;
        for (size_t k = 0; k < d.steps.size(); ++k)
            if (d.steps[k].type == type && idx < 0) idx = (int)k;
        if (idx < 0) {
            d.steps.insert(d.steps.end() - 1, model::new_step(s.sim->model().x.schema, type));
            idx = (int)d.steps.size() - 2;
        }
        prog_edit().sel[4] = idx;
        app.go(PageId::Program, 5);
    } else if (name == "lib-mine") app.go(PageId::Program, 105);
    else if (name == "lib-tpl") { prog_edit().lib_tpl = true; app.go(PageId::Program, 105); }
    else if (name == "prog-run") app.go(PageId::Program, 3);
    else if (name == "prog-abort-ask") { app.go(PageId::Program, 3); app.abort_confirm(3); }
    else if (name == "prog-done") { s.sim->inject_prog_done(3); refresh(); app.go(PageId::Program, 3); }
    else if (name == "prog-aborted") { s.sim->inject_prog_aborted(3); refresh(); app.go(PageId::Program, 3); }
    else if (name == "leak-setup") app.go(PageId::Program, 200);
    else if (name == "leak-run") { s.sim->inject_leak("run"); refresh(); app.go(PageId::Program, 200); }
    else if (name == "leak-result") { s.sim->inject_leak("fail"); refresh(); app.go(PageId::Program, 200); }
    else if (name == "leak-pass") { s.sim->inject_leak("pass"); refresh(); app.go(PageId::Program, 200); }
    else if (name == "curve-gas") app.go(PageId::Curve, 0);
    else if (name == "curve-temp") app.go(PageId::Curve, 1);
    else if (name == "curve-press") app.go(PageId::Curve, 2);
    else if (name == "curve-three") app.go(PageId::Curve, 3);
    else if (name == "curve-cursor" || name == "curve-three-cursor") {
        curve_debug_cursor(app.m().snap.ts - 5 * 60000LL);
        app.go(PageId::Curve, name == "curve-cursor" ? 1 : 3);
    }
    else if (name == "rec-list") { records_select() = "run-1125-1305"; app.go(PageId::Records, 0); }
    else if (name == "rec-abort") { records_select() = "run-1125-0910"; app.go(PageId::Records, 0); }
    else if (name == "rec-export") { records_select() = "run-1125-1305"; app.go(PageId::Records, 0); records_open_export(app); }
    else if (name == "rec-files") app.go(PageId::Records, 1);
    else if (name == "rec-range-export") { app.go(PageId::Records, 1); records_open_range_export(app); }
    else if (name == "set-general") app.go(PageId::Settings, 0);
    else if (name == "set-params") app.go(PageId::Settings, 1);
    else if (name == "set-pid") app.go(PageId::Settings, 2);
    else if (name == "set-calib") app.go(PageId::Settings, 3);
    else if (name == "set-channels") app.go(PageId::Settings, 4);
    else if (name == "set-net") app.go(PageId::Settings, 5);
    else if (name == "set-net-pw") { app.go(PageId::Settings, 5); settings_open_wifi_password(app, "Lab-2.4G", "lab12345"); }  // 预览：框里已经打了 8 位
    else if (name == "set-comm") { s.sim->inject_stir_offline(); refresh(); app.go(PageId::Settings, 6); }
    else if (name == "set-data") app.go(PageId::Settings, 7);
    else if (name == "set-user") app.go(PageId::Settings, 8);
    else if (name == "set-about") app.go(PageId::Settings, 9);
    else if (name == "set-quit") { app.go(PageId::Settings, 0); settings_confirm_quit(app); }
    else if (name == "main-remote") { s.sim->inject_remote_controller(); refresh(); app.go(PageId::Home, 0); }
    else if (name == "prog-paused") { s.act->pause_program(3); refresh(); app.go(PageId::Program, 3); }
    else if (name == "pause-ask") { app.go(PageId::Program, 3); app.pause_confirm(3); }
    else if (name == "chan-quick-paused") { s.act->pause_program(3); refresh(); app.go(PageId::Home, 0); app.open_quick(3); }
    else if (name == "set-net-wired" || name == "set-net-wired-kbd" || name == "set-net-wired-apply") {
        kit::AlarmFull::hide();
        kit::Bubble::hide();
        settings_debug_wired(app, name == "set-net-wired" ? 0 : name == "set-net-wired-kbd" ? 1 : 2);
    }
    else if (name == "chan-quick-on") {  // 5 号加热中 + 进气阀开（先开手动阀控）+ 搅拌开着
        s.act->manual_valve(true);
        s.act->heat(5, true);
        s.act->set_valve(5, true);
        s.act->stir_run(true);
        refresh();
        kit::AlarmFull::hide();  // 模拟数据里 7 号的超压联锁全屏会盖住主页：这一张只看面板和右边竖栏
        app.go(PageId::Home, 0);
        app.open_quick(5);
    }
    else if (name == "main-paused") { s.act->pause_program(3); refresh(); app.go(PageId::Home, 0); }
    else std::fprintf(stderr, "不认识的页面 %s（可用：见 --help）\n", name.c_str());
}

std::unique_ptr<Session> new_session(int W, int H, const Options& o) {
    reset_page_state();
    auto s = std::make_unique<Session>();
    s->t0 = tick_ms();
    if (o.sim) {
        s->sim = std::make_unique<model::SimSource>();
        s->log = std::make_unique<model::LoggingActions>(s->sim.get());
        s->sim->set_language(lang_code(lang()));  // 模拟后台记住的界面语言（真机由 PUT /system/language 保存）
        s->act = s->log.get();
    } else {
        net::Endpoint ep;
        std::string err;
        if (!net::parse_endpoint(o.server, ep, &err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            std::exit(2);
        }
        s->net = std::make_unique<net::NetBackend>(ep, s->mailbox, s->ui);
        s->act = &s->net->actions();
        s->net->start();
    }
    // 命令结果：失败照抄后台的中文 message，成功时只有后台给了提示（warnings）才弹
    s->act->on_result = [](bool ok, const std::string& msg) {
        if (!msg.empty()) kit::toast(msg, ok);
    };
    s->app = std::make_unique<App>(*s->act, W, H);
    s->app->build(lv_screen_active());
    pump(*s);
    return s;
}

#if defined(REACTOR_HEADLESS) && REACTOR_HEADLESS
void teardown(std::unique_ptr<Session>& s) {
    s->app->close_overlays();
    kit::Bubble::hide();
    kit::AlarmFull::hide();
    lv_obj_clean(lv_layer_top());
    lv_obj_clean(lv_layer_sys());
    lv_obj_clean(lv_screen_active());
    s.reset();
}
#endif

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);  // 日志一行一行进 journal（不然要等退出才一起出来）
    int W = 1280, H = 800;
    bool size_given = false;
    float scale_arg = 0;
    std::string fonts, shot = "reactor-hmi.bmp", page = "main-f1", shots_dir, lang_arg = "zh";
    Options opt;
    const char* env_srv = std::getenv("REACTOR_HMI_SERVER");
    opt.server = env_srv && *env_srv ? env_srv : "unix:/run/reactord/hmi.sock";
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--width") { W = std::atoi(next().c_str()); size_given = true; }
        else if (a == "--height") { H = std::atoi(next().c_str()); size_given = true; }
        else if (a == "--scale") scale_arg = (float)std::atof(next().c_str());
        else if (a == "--fonts") fonts = next();
        else if (a == "--font") next();  // 旧参数，忽略
        else if (a == "--shot") shot = next();
        else if (a == "--shots") shots_dir = next();
        else if (a == "--page") page = next();
        else if (a == "--lang") lang_arg = next();
        else if (a == "--sim") opt.sim = true;
        else if (a == "--server") opt.server = next();
        else if (a == "--wait-ms") opt.wait_ms = std::atoi(next().c_str());
        else if (a == "--touch") opt.touch = next();
        else if (a == "--selftest-net") return net::selftest_main();
        else if (a == "--fake-serve") { std::string pth = next(); return net::fake_serve_main(pth, i + 1 < argc ? std::atoi(argv[i + 1]) : 0); }
        else if (a == "--help" || a == "-h") {
            std::printf("reactor-hmi [--sim | --server unix:/run/reactord/hmi.sock | --server tcp://H:P] [--selftest-net]\n"
                        "            [--width W] [--height H] [--fonts DIR] [--lang zh|en] [--page NAME] [--shot F.bmp] [--shots DIR] [--wait-ms N]\n页面：");
            for (auto& n : page_names()) std::printf(" %s", n.c_str());
            std::printf("\n");
            return 0;
        }
    }
    (void)size_given;  // 只有全屏 SDL 版用它
    if (lang_arg == "en") set_lang(Lang::En);

    lv_init();
    lv_tick_set_cb(tick_ms);

#if defined(REACTOR_HEADLESS) && REACTOR_HEADLESS
    g_w = W; g_h = H;
    g_fb.assign(static_cast<size_t>(W) * H, 0);
    lv_display_t* disp = lv_display_create(W, H);
    static std::vector<uint8_t> buf;
    buf.resize(static_cast<size_t>(W) * H * 4);
    lv_display_set_buffers(disp, buf.data(), nullptr, static_cast<uint32_t>(buf.size()), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(disp, flush_cb);
    lv_indev_t* touch = lv_indev_create();
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, fake_touch_read);
#elif LV_USE_SDL
    // 板子（RK 类 ARM + X11）上 SDL 的显卡加速画不出东西：默认用软件绘图（环境变量 SDL_RENDER_DRIVER 可以改回来）
    ::setenv("SDL_RENDER_DRIVER", "software", 0);
#if LV_SDL_FULLSCREEN
    if (!size_given && SDL_Init(SDL_INIT_VIDEO) == 0) {
        SDL_DisplayMode dm;
        if (SDL_GetDesktopDisplayMode(0, &dm) == 0 && dm.w > 0 && dm.h > 0) { W = dm.w; H = dm.h; }
    }
#endif
    lv_display_t* disp = lv_sdl_window_create(W, H);
    lv_sdl_mouse_create();
#elif LV_USE_X11
    lv_display_t* disp = lv_x11_window_create("reactor-hmi", W, H);
    lv_x11_inputs_create(disp, nullptr);
#else
#error "没有选显示后端：REACTOR_USE_SDL / REACTOR_USE_X11 / REACTOR_HEADLESS 选一个"
#endif
    (void)disp;

    // 界面按设计像素（1280×720 为基准）写，这里定屏幕上放大几倍；字体、图标按这个倍数直接生成清楚的
    float sc = scale_arg > 0 ? scale_arg : std::max(1.0f, std::min(W / 1280.0f, H / 720.0f));
    scale::set(sc);
    const int DW = (int)std::lround(W / sc), DH = (int)std::lround(H / sc);  // 设计像素下的屏幕大小

    FontSet fs = fonts_init(fonts, argv[0]);
    std::printf("reactor-hmi %dx%d（缩放 %.2f，排版 %dx%d），字体：%s\n", W, H, sc, DW, DH, fs.summary.c_str());

    auto session = new_session(DW, DH, opt);

#if defined(REACTOR_HEADLESS) && REACTOR_HEADLESS
    auto render = [&](const std::string& name, const std::string& path) {
        if (session->net) {
            // 连后台：先等连上、REST 数据取回来（最多 --wait-ms），连不上就截「正在连接后台服务…」
            int64_t end = tick_ms() + opt.wait_ms;
            while ((int64_t)tick_ms() < end && !session->net->connected()) {
                pump(*session);
                lv_timer_handler();
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            for (int i = 0; i < 50 && session->net->connected(); ++i) {
                pump(*session);
                lv_timer_handler();
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }
        setup_page(*session, name);
        auto run_for = [&](int ms) {
            int64_t until = tick_ms() + ms;
            do {
                pump(*session);
                lv_timer_handler();
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            } while ((int64_t)tick_ms() < until);
        };
        for (int i = 0; i < 6; ++i) run_for(0);
        // 模拟触摸脚本
        size_t pos = 0;
        while (pos < opt.touch.size()) {
            size_t e = opt.touch.find(',', pos);
            std::string a = opt.touch.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
            pos = e == std::string::npos ? opt.touch.size() : e + 1;
            if (a.empty()) continue;
            std::vector<int> v;
            for (size_t k = 1; k < a.size();) {
                size_t c = a.find(':', k);
                v.push_back(std::atoi(a.substr(k, c == std::string::npos ? std::string::npos : c - k).c_str()));
                k = c == std::string::npos ? a.size() : c + 1;
            }
            if (a[0] == 't' && v.size() >= 2) {
                g_touch = {v[0], v[1], true};
                run_for(80);
                g_touch.down = false;
                run_for(80);
            } else if (a[0] == 'd' && v.size() >= 4) {
                g_touch = {v[0], v[1], true};
                run_for(80);
                for (int k = 1; k <= 10; ++k) {
                    g_touch.x = v[0] + (v[2] - v[0]) * k / 10;
                    g_touch.y = v[1] + (v[3] - v[1]) * k / 10;
                    run_for(40);
                }
            } else if (a[0] == 'u') {
                g_touch.down = false;
                run_for(80);
            } else if (a[0] == 'w' && !v.empty()) {
                run_for(v[0]);
            }
        }
        lv_refr_now(nullptr);
        if (!write_bmp(path)) { std::fprintf(stderr, "写不了 %s\n", path.c_str()); return false; }
        std::printf("已写出 %s\n", path.c_str());
        return true;
    };
    if (!shots_dir.empty()) {
        for (auto& n : page_names()) {
            if (!render(n, shots_dir + "/" + n + ".bmp")) return 1;
            teardown(session);
            session = new_session(DW, DH, opt);
        }
        return 0;
    }
    return render(page, shot) ? 0 : 1;
#else
    setup_page(*session, page);
    uint32_t last_pump = 0;
#if LV_USE_SDL && LV_SDL_FULLSCREEN
    // 开机时界面可能比「切到 1280×800」更早启动：窗口按 1920×1080 建好后分辨率才变，界面铺不满、触摸也对不上。
    // （窗口是「桌面全屏」，SDL 不会自己切分辨率，见 lv_sdl_window.c；这里只管别人改了分辨率的情况）
    // 全屏时每 5 s 用 `xrandr --current` 看一次屏幕大小（板子上的 SDL 2.0.10 不会更新桌面分辨率的缓存，只能问 X），
    // 连续两次和窗口大小不一样 → 退出，由 reactord-hmi.service（Restart=always）重新拉起
    uint32_t last_mode_check = tick_ms();
    int mode_mismatch = 0;
    auto screen_size = [](int& w, int& h) {
        FILE* f = ::popen("xrandr --current 2>/dev/null", "r");
        if (!f) return false;
        char line[256];
        bool ok = false;
        while (std::fgets(line, sizeof line, f))
            if (const char* c = std::strstr(line, " current ")) { ok = std::sscanf(c, " current %d x %d", &w, &h) == 2; break; }
        ::pclose(f);
        return ok && w > 0 && h > 0;
    };
    // 和窗口大小（W×H）比：屏幕被别人改了（开机时桌面自动登录会把屏幕改回 1920×1080，还会盖住界面）→ 重启界面，
    // 服务的 ExecStartPre 先把屏幕切回 1280×800，新窗口也在桌面上面。
    // 防死循环：2 分钟内因为这个重启超过 3 次就不再管（记在 /tmp，开机清空）
    bool watch_mode = true;
    {
        const char* rec = "/tmp/reactor-hmi-mode-restarts";
        long long first = 0;
        int n = 0;
        if (FILE* f = std::fopen(rec, "r")) {
            if (std::fscanf(f, "%lld %d", &first, &n) != 2) { first = 0; n = 0; }
            std::fclose(f);
        }
        long long t = (long long)std::time(nullptr);
        if (t - first > 120) { first = t; n = 0; }
        if (n >= 3) {
            watch_mode = false;
            std::printf("reactor-hmi：2 分钟内已因分辨率变化重启 %d 次，不再自动重启\n", n);
        }
    }
    int start_w = 0, start_h = 0;
    if (screen_size(start_w, start_h) && (start_w != W || start_h != H))
        std::printf("reactor-hmi：启动时屏幕是 %dx%d，窗口按 %dx%d 建的\n", start_w, start_h, W, H);
#endif
    for (;;) {
        uint32_t now = tick_ms();
        if (now - last_pump >= (session->net ? 30u : 200u)) { pump(*session); last_pump = now; }
        if (session->net && session->net->quit_requested()) break;  // 设置 · 退出程序：只退界面
#if LV_USE_SDL && LV_SDL_FULLSCREEN
        if (!size_given && now - last_mode_check >= 5000) {
            last_mode_check = now;
            int sw = 0, sh = 0;
            bool differs = watch_mode && screen_size(sw, sh) && (sw != W || sh != H);
            mode_mismatch = differs ? mode_mismatch + 1 : 0;
            if (mode_mismatch >= 2) {
                std::printf("reactor-hmi：屏幕是 %dx%d，窗口是 %dx%d，退出后重新启动\n", sw, sh, W, H);
                const char* rec = "/tmp/reactor-hmi-mode-restarts";
                long long first = 0, t = (long long)std::time(nullptr);
                int n = 0;
                if (FILE* f = std::fopen(rec, "r")) {
                    if (std::fscanf(f, "%lld %d", &first, &n) != 2) { first = 0; n = 0; }
                    std::fclose(f);
                }
                if (t - first > 120) { first = t; n = 0; }
                if (FILE* f = std::fopen(rec, "w")) {
                    std::fprintf(f, "%lld %d\n", first, n + 1);
                    std::fclose(f);
                }
                std::fflush(stdout);
                return 75;
            }
        }
#endif
        uint32_t wait = lv_timer_handler();
        std::this_thread::sleep_for(std::chrono::milliseconds(wait < 5 ? 5 : (wait > 30 ? 30 : wait)));
    }
    session.reset();
    return 0;
#endif
}
