#!/usr/bin/env bash
# 等桌面登录完成再启动触屏界面（reactord-hmi.service 的 ExecStartPre，在 set-display.sh 之前）。
#
# 为什么要这个：板子开机自动登录 LXQt 桌面。界面服务如果比桌面早起来：
#   - 那时还没有窗口管理器（openbox），全屏请求没人处理，桌面起来后界面变成带标题栏的普通窗口、被桌面盖住；
#   - 桌面登录时按自己的显示设置把屏幕改回 1920×1080。
# 所以先等桌面（pcmanfm-qt --desktop / lxqt-panel / openbox）起来，再多等几秒让它改完分辨率，
# 然后 set-display.sh 切回 1280×800，最后才启动界面 —— 界面窗口在最上面，分辨率也对。
#
# 可重复运行：桌面已经在了（比如界面崩溃后 systemd 重新拉起）就几乎不等。最多等 90 s，等不到也放行（没装桌面的板子）。
# 环境变量：REACTOR_DESKTOP_WAIT（最多等几秒，默认 90）、REACTOR_DESKTOP_SETTLE（桌面起来后再等几秒，默认 5）
set -u

MAX="${REACTOR_DESKTOP_WAIT:-90}"
SETTLE="${REACTOR_DESKTOP_SETTLE:-5}"
ME="$(id -un)"

desktop_up() {
    pgrep -u "$ME" -f 'pcmanfm-qt --desktop' >/dev/null 2>&1 ||
        pgrep -u "$ME" -x lxqt-panel >/dev/null 2>&1 ||
        pgrep -u "$ME" -x openbox >/dev/null 2>&1
}

if desktop_up; then
    # 桌面早就在了（不是开机）：不用再等它改分辨率
    exit 0
fi

for ((i = 0; i < MAX; i++)); do
    if desktop_up; then
        echo "wait-desktop: 桌面已起来（${i} s），再等 ${SETTLE} s"
        sleep "$SETTLE"
        exit 0
    fi
    sleep 1
done
echo "wait-desktop: ${MAX} s 内没等到桌面，直接启动界面" >&2
exit 0
