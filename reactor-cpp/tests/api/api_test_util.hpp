// tests/api 公用：在进程里起完整的后台（模拟硬件 + 控制线程 + 自动化 + 接口层 + 真 socket：127.0.0.1:随机端口 + 临时 Unix socket）。
// TCP 入口和生产一样缺省加密（证书在 <临时目录>/tls/）；tweak 里设 cfg.tls = false 测明文。
#pragma once
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>

#include "api/api_service.hpp"
#include "common/clock.hpp"
#include "ctl/ctl_automation.hpp"
#include "ctl/ctl_clock.hpp"
#include "ctl/ctl_core.hpp"
#include "hw/hardware.hpp"
#include "net/crypto.hpp"
#include "net/net_test_client.hpp"
#include "net/tls_test_client.hpp"
#include "net/server.hpp"
#include "store/data_logger.hpp"
#include "store/event_store.hpp"
#include "store/program_library.hpp"
#include "store/session.hpp"
#include <functional>
#include <map>
#include <optional>

namespace apitest {

using namespace reactor;
using json = nlohmann::json;

struct Resp {
    int status = 0;
    json body;
    std::string raw;
    std::map<std::string, std::string> headers;
    std::string h(const std::string& n) const {
        auto it = headers.find(n);
        return it == headers.end() ? "" : it->second;
    }
};

struct ApiRig {
    std::string dir;
    std::unique_ptr<store::EventStore> events;
    std::unique_ptr<store::DataLogger> logger;
    std::unique_ptr<store::SessionBook> sessions;
    std::unique_ptr<store::ProgramLibrary> library;
    std::unique_ptr<hw::Hardware> hw;
    ctl::SystemClock clock;
    std::unique_ptr<ctl::ControlCore> core;
    std::unique_ptr<ctl::Automation> au;
    std::unique_ptr<api::ApiService> api;
    std::unique_ptr<net::Server> srv;
    std::string sock;
    int port = 0;
    bool tls = true;
    std::shared_ptr<net::TlsCertStore> tls_store;
    std::atomic<int64_t> wall_skew_ms{0};   // 接口层的墙钟拨快多少（测「PC 控制中」60 s 过期）

    // nmcli：默认没有（GET /network 回 available=false）；网络测试传一个假 nmcli 脚本
    explicit ApiRig(std::function<void(net::ApiConfig&)> tweak = {}, std::vector<std::string> nmcli = {"/nonexistent-nmcli"}) {
        char tmpl[] = "/tmp/rapi-XXXXXX";
        dir = mkdtemp(tmpl);
        events = std::make_unique<store::EventStore>(dir);
        logger = std::make_unique<store::DataLogger>(dir, nullptr, events.get());
        sessions = std::make_unique<store::SessionBook>([this](const std::string& rel, const std::string& j) { logger->write_file(rel, j); });
        library = std::make_unique<store::ProgramLibrary>(dir);
        hw = hw::make_hardware(hw::HardwareConfig::for_sim());
        ctl::CoreOptions opt;
        opt.tick_ms = 200;
        opt.watchdog = false;
        ctl::CoreDeps d;
        d.hw = hw.get();
        d.clock = &clock;
        d.logger = logger.get();
        core = std::make_unique<ctl::ControlCore>(std::move(d), opt);
        ctl::AutomationDeps ad;
        ad.core = core.get();
        ad.logger = logger.get();
        ad.sessions = sessions.get();
        ad.library = library.get();
        au = std::make_unique<ctl::Automation>(ad);

        net::ApiConfig cfg;
        cfg.enabled = true;
        cfg.bind = "127.0.0.1";
        cfg.http_port = 0;
        cfg.write_rate_limit_per_sec = 1000;
        if (tweak) tweak(cfg);
        tls = cfg.tls;
        if (tls) {
            tls_store = std::make_shared<net::TlsCertStore>(dir + "/tls", "test");
            tls_store->load_or_create();
        }

        api::ApiDeps apid;
        apid.cfg = cfg;
        apid.core = core.get();
        apid.automation = au.get();
        apid.logger = logger.get();
        apid.events = events.get();
        apid.sessions = sessions.get();
        apid.library = library.get();
        apid.hw = hw.get();
        apid.data_dir = dir;
        apid.usb_root = dir + "/media";
        apid.config_dir = dir;
        apid.nmcli = nmcli;
        apid.tls = tls_store;
        apid.wall_ms = [this] { return reactor::wall_ms() + wall_skew_ms.load(); };
        api = std::make_unique<api::ApiService>(apid);
        core->start();

        net::ServerOptions so = net::server_options_from_config(cfg);
        so.tcp_bind = "127.0.0.1";
        so.tcp_port = 0;
        so.tcp_bind_retry_ms = 0;
        so.worker_threads = 8;
        so.method_mismatch_as_404 = true;
        so.tls = tls_store;
        sock = dir + "/hmi.sock";
        so.unix_path = sock;
        srv = std::make_unique<net::Server>(so, cfg);
        api->register_routes(srv->router());
        api->attach(srv.get());
        api->start();
        std::string err;
        srv->start(&err);
        port = srv->tcp_port();
        for (int i = 0; i < 100 && !core->snapshot(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ~ApiRig() {
        srv->stop();
        api->stop();
        core->shutdown(true);
        api.reset();
        srv.reset();
        au.reset();
        logger->stop();
        events->stop();
        if (std::system(("rm -rf '" + dir + "'").c_str()) != 0) {}
    }

    // TCP（PC 入口，不鉴权）或 Unix（unix = true，触屏）
    Resp call(bool unix, const std::string& method, const std::string& path, const std::string& body = "", const std::string& extra = "") {
        Resp r;
        std::string hdr = extra;
        if (!body.empty()) hdr += "Content-Type: application/json\r\n";
        nettest::HttpResp h;
        if (!unix && tls) {   // PC 入口：HTTPS
            nettest::TlsClient c;
            if (!c.connect(port)) return r;
            c.send_all(nettest::build(method, path, "", body, hdr));
            std::string buf;
            h = nettest::read_response_io(c.reader(), buf, 15000, method == "HEAD");
        } else {
            int fd = unix ? nettest::connect_unix(sock) : nettest::connect_tcp(port);
            if (fd < 0) return r;
            nettest::send_all(fd, nettest::build(method, path, "", body, hdr));
            std::string buf;
            h = nettest::read_response(fd, buf, 15000, method == "HEAD");
            ::close(fd);
        }
        r.status = h.status;
        r.raw = h.body;
        r.headers = h.headers;
        r.body = json::parse(h.body, nullptr, false);
        return r;
    }
    Resp tcp(const std::string& m, const std::string& p, const std::string& body = "", const std::string& extra = "") {
        return call(false, m, p, body, extra);
    }
    Resp local(const std::string& m, const std::string& p, const std::string& body = "", const std::string& extra = "") {
        return call(true, m, p, body, extra);
    }
    static std::string idem(const std::string& k) { return "Idempotency-Key: " + k + "\r\n"; }
    // X-Client-Name：按约定百分号编码 UTF-8
    static std::string client(const std::string& name) { return "X-Client-Name: " + net::url_encode_component(name) + "\r\n"; }

    // PC 入口的 WS（缺省 WSS）；tc 要和 ws 活得一样久
    bool open_ws(nettest::TlsClient& tc, nettest::WsClient& ws, const std::string& path) {
        if (!tls) return ws.open(port, path, "");
        if (!tc.connect(port)) return false;
        ws.sender = tc.sender();
        ws.reader = tc.reader();
        return ws.open_fd(tc.fd, path, "");
    }

    // 触屏（Unix 入口）打开 / 关闭「允许远程控制」；返回 PATCH 的 HTTP 状态
    int allow_remote(bool on) {
        auto st = local("GET", "/api/v1/settings");
        int64_t rev = st.body.value("revision", static_cast<int64_t>(0));
        auto r = local("PATCH", "/api/v1/settings",
                       json{{"revision", rev}, {"values", {{"remote.allowRemoteControl", on}}}}.dump());
        // GET /settings 读的是快照里的设置副本：等下一个控制周期生效
        if (r.status == 200)
            for (int i = 0; i < 100; ++i) {
                if (local("GET", "/api/v1/settings").body["remote"]["allowRemoteControl"] == on) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        return r.status;
    }

};

template <class F>
bool wait_until(F f, int ms = 5000) {
    for (int i = 0; i < ms / 20; ++i) {
        if (f()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return f();
}

}  // namespace apitest
