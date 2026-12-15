#!/system/bin/sh
# Xiaoba 模块 - 开机启动脚本 (v2 安全版)
#
# 安全设计（针对 v1 bootloop 事故的修复）：
#   1. 开机第一件事是清理 v1 可能遗留的 /data/user/0 挂载
#   2. 等 sys.boot_completed=1 之后才启动 daemon，boot 阶段不碰任何数据
#   3. daemon 内部还有第二层 boot-guard

MODDIR=${0%/*}
XB=/data/adb/xiaoba
BIN=$MODDIR/bin

scrub_mounts() {
  grep -E ' /data/(user|data)/' /proc/mounts 2>/dev/null | while read dev mnt rest; do
    case "$dev" in
      */data/adb/xiaoba/*)
        umount -l "$mnt" 2>/dev/null
        echo "boot-guard: detached $mnt" >> $XB/daemon.log 2>/dev/null
        ;;
    esac
  done
}

mkdir -p $XB/envs $XB/slots $XB/apps $XB/geo $XB/proxy $XB/logs
chmod 700 $XB 2>/dev/null
chmod 755 $BIN 2>/dev/null

# 第一优先级：清理遗留挂载
scrub_mounts

# 首次安装铺模板
if [ ! -f $XB/.inited ]; then
  cp -f $MODDIR/templates/geo/*.json   $XB/geo/   2>/dev/null
  cp -f $MODDIR/templates/proxy/*.json $XB/proxy/ 2>/dev/null
  touch $XB/.inited
fi

# 等系统完全启动
i=0
while [ $i -lt 120 ]; do
  [ "$(getprop sys.boot_completed)" = "1" ] && break
  sleep 2
  i=$((i+1))
done

# 额外稳定期
sleep 5

scrub_mounts

pkill -f xiaoba-daemon 2>/dev/null
sleep 1

$BIN/xiaoba-daemon -f >/dev/null 2>&1 &

(
  while true; do
    sleep 30
    if ! pgrep -f xiaoba-daemon >/dev/null 2>&1; then
      scrub_mounts
      $BIN/xiaoba-daemon -f >/dev/null 2>&1 &
    fi
  done
) &

exit 0