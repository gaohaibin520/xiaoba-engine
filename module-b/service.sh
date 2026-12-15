#!/system/bin/sh
# ================================================================
# Xiaoba 引擎模块 - 开机脚本
# ================================================================
# 做两件事：
#   1. 【安全】清理 v1 遗留的 mount --bind —— 不解掉会让 system_server 崩溃
#   2. 【自启】如果 /data/adb/xiaoba/autostart 存在，拉起 daemon
#
# 自启是**文件开关**，不是写死的：
#   开：touch /data/adb/xiaoba/autostart   （或模块 WebUI 点按钮）
#   关：rm -f /data/adb/xiaoba/autostart   （或模块 WebUI 点按钮）
#
# 为什么用文件而不是改脚本：
#   service.sh 在模块目录里，改动会被下一次刷模块覆盖，而且改坏了要重新刷。
#   开关文件在 /data 下，重启也不丢，误操作删掉就等于关，绝不会有副作用。
#
# 自启失败为什么不会 bootloop：
#   daemon 用 nohup + & 完全脱离，service.sh 不等它、不检查它的返回值，
#   无论 daemon 起没起来，这个脚本都在 1 秒内 exit 0。
# ================================================================

XB=/data/adb/xiaoba
DAEMON="$XB/bin/xiaoba-daemon"
LOG="$XB/logs/boot.log"

# 目录不存在 = 没装过，直接退出
[ -d "$XB" ] || exit 0

mkdir -p "$XB/logs" 2>/dev/null

# ---- 1. 安全清理：解掉任何指向 xiaoba 的异常挂载（v1 遗留）----
grep -E ' /data/(user|data)/' /proc/mounts 2>/dev/null | while read dev mnt rest; do
  case "$dev" in
    */xiaoba/*)
      umount -l "$mnt" 2>/dev/null
      echo "[$(date)] boot-guard: detached $mnt" >> "$LOG" 2>/dev/null
      ;;
  esac
done

# ---- 2. 自启（看开关文件）----
if [ -f "$XB/autostart" ]; then
  if [ -x "$DAEMON" ]; then
    # 已经在跑就不重复起（比如模块被热重装）
    if pidof xiaoba-daemon >/dev/null 2>&1; then
      echo "[$(date)] autostart: already running (pid=$(pidof xiaoba-daemon))" >> "$LOG"
    else
      # setsid 让它彻底脱离本 shell 的会话，service.sh 退出后它继续活着
      nohup "$DAEMON" -d >/dev/null 2>&1 &
      # 给 1 秒让 socket 建起来，仅用于写日志，不影响开机
      sleep 1
      P=$(pidof xiaoba-daemon)
      if [ -n "$P" ]; then
        echo "[$(date)] autostart: started pid=$P" >> "$LOG"
      else
        echo "[$(date)] autostart: FAILED to start" >> "$LOG"
      fi
    fi
  else
    echo "[$(date)] autostart: daemon not executable ($DAEMON)" >> "$LOG"
  fi
else
  echo "[$(date)] autostart: disabled (no flag file)" >> "$LOG"
fi

# 无论上面发生什么，都以 0 退出。开机脚本永远不能让开机失败。
exit 0