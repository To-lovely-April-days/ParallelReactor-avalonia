// 网络接口（PUT /network/ip iface=ethernet，GET /network 有线网口字段）：用一个假 nmcli 脚本（记参数、按状态文件回话）
#include <sys/stat.h>

#include <fstream>
#include <sstream>

#include "api/api_test_util.hpp"
#include "testing.hpp"
#include <string>
#include <vector>

using namespace apitest;

namespace {

std::string slurp(const std::string& p) {
    std::ifstream f(p);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// 假 nmcli：有线网口 eth0 没插线（unavailable），WiFi 没连；connection add 之后才有 reactor-wired；
// modify 把 ipv4.method / addresses / gateway 记到状态文件；up 在没插线时失败（和真 nmcli 一样）
std::string make_fake_nmcli(const std::string& dir) {
    std::string sh = dir + "/nmcli.sh";
    std::ofstream f(sh);
    f << "#!/bin/sh\n"
         "D='" << dir << "'\n"
         "echo \"$*\" >> \"$D/nmcli.log\"\n"
         "case \"$*\" in\n"
         "  '-t -f DEVICE,TYPE,STATE,CONNECTION device status') printf 'eth0:ethernet:unavailable:--\\nwlan0:wifi:disconnected:--\\n' ;;\n"
         "  '-t radio wifi') echo disabled ;;\n"
         "  '-t -f NAME,TYPE,DEVICE connection show') [ -f \"$D/wired\" ] && echo 'reactor-wired:802-3-ethernet:' ;;\n"
         "  '-g connection.interface-name connection show reactor-wired') echo eth0 ;;\n"
         "  '-g ipv4.method,ipv4.addresses,ipv4.gateway connection show reactor-wired') cat \"$D/wired\" ;;\n"
         "  'connection add type ethernet ifname eth0 con-name reactor-wired connection.autoconnect yes') printf 'auto\\n' > \"$D/wired\" ;;\n"
         "  'connection modify reactor-wired ipv4.method manual'*) shift 6; printf 'manual\\n%s\\n%s\\n' \"$1\" \"$3\" > \"$D/wired\" ;;\n"
         "  'connection modify reactor-wired ipv4.method auto'*) printf 'auto\\n' > \"$D/wired\" ;;\n"
         "  'connection up'*) echo 'no carrier' >&2; exit 4 ;;\n"
         "esac\n"
         "exit 0\n";
    f.close();
    chmod(sh.c_str(), 0755);
    return sh;
}

}  // namespace

TEST(api_network, ethernet_static_ip_set_and_read_back) {
    char tmpl[] = "/tmp/rnm-XXXXXX";
    std::string nd = mkdtemp(tmpl);
    ApiRig t({}, {"/bin/sh", make_fake_nmcli(nd)});

    // 还没配过有线：自动，没插线
    auto g0 = t.local("GET", "/api/v1/network");
    CHECK_EQ(g0.status, 200);
    CHECK(g0.body["ethernetPresent"].get<bool>());
    CHECK(!g0.body["ethernetPlugged"].get<bool>());
    CHECK(g0.body["ethernetDhcp"].get<bool>());

    // 参数检查
    CHECK_EQ(t.local("PUT", "/api/v1/network/ip", R"({"mode":"manual","iface":"lan","address":"192.168.10.10","prefix":24})").status, 400);
    auto bad = t.local("PUT", "/api/v1/network/ip", R"({"mode":"manual","iface":"ethernet","address":"192.168.10.300","prefix":24})");
    CHECK_EQ(bad.body["error"]["code"].get<std::string>(), std::string("PARAM_OUT_OF_RANGE"));

    // 设固定地址：新建 reactor-wired → modify → up（没插线失败，但配置已存）
    auto put = t.local("PUT", "/api/v1/network/ip", R"({"mode":"manual","iface":"ethernet","address":"192.168.10.10","prefix":24,"gateway":""})");
    CHECK_EQ(put.status, 200);
    CHECK(put.body["result"]["waitCable"].get<bool>());
    std::string log = slurp(nd + "/nmcli.log");
    CHECK(log.find("connection add type ethernet ifname eth0 con-name reactor-wired") != std::string::npos);
    CHECK(log.find("connection modify reactor-wired ipv4.method manual ipv4.addresses 192.168.10.10/24 ipv4.gateway") != std::string::npos);
    CHECK(log.find("connection up reactor-wired ifname eth0") != std::string::npos);

    // 读回：固定地址 + 掩码
    auto g1 = t.local("GET", "/api/v1/network");
    CHECK(!g1.body["ethernetDhcp"].get<bool>());
    CHECK_EQ(g1.body["ethernetStaticIp"].get<std::string>(), std::string("192.168.10.10"));
    CHECK_EQ(g1.body["ethernetStaticMask"].get<std::string>(), std::string("255.255.255.0"));

    // 改回自动：不再新建连接
    CHECK_EQ(t.local("PUT", "/api/v1/network/ip", R"({"mode":"dhcp","iface":"ethernet"})").status, 200);
    auto g2 = t.local("GET", "/api/v1/network");
    CHECK(g2.body["ethernetDhcp"].get<bool>());
    log = slurp(nd + "/nmcli.log");
    CHECK_EQ(log.find("connection add"), log.rfind("connection add"));

    // WiFi（默认 iface）：没连 WiFi 时照旧报 NOT_FOUND
    CHECK_EQ(t.local("PUT", "/api/v1/network/ip", R"({"mode":"dhcp"})").body["error"]["code"].get<std::string>(), std::string("NOT_FOUND"));
}
