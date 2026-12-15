#!/system/bin/sh
# ================================================
# Xiaoba 引擎安装脚本（在手机上以 root 执行）
# ================================================
# 用法：
#   1. 把整个 xiaoba-engine 目录推到 /data/local/tmp/
#   2. su -c 'sh /data/local/tmp/xiaoba-engine/install.sh'
#
# 做的事：
#   - 建立 /data/adb/xiaoba 目录结构
#   - 放置引擎二进制 xiaoba-daemon 与命令行 xiaoba-cli
#   - 铺入定位/代理模板
#   - 装一个极简自启脚本（可选，见 --autostart）
#
# 不做的事（重要）：
#   - 不修改任何系统属性
#   - 不挂载任何目录
#   - 不碰任何 App 数据
#   - 不创建 Magisk/KernelSU 模块（除非显式要求 --autostart）
# ================================================

set -e

SRC=$(cd "$(dirname "$0")" && pwd)
XB=/data/adb/xiaoba
AUTOSTART=0

for a in "$@"; do
  [ "$a" = "--autostart" ] && AUTOSTART=1
done

if [ "$(id -u)" != "0" ]; then
  echo "错误：需要 root 权限运行"
  echo "  su -c 'sh $0'"
  exit 1
fi

echo "== Xiaoba 引擎安装 =="
echo "源目录: $SRC"
echo "目标:   $XB"
echo ""

# ---- 1. 目录 ----
mkdir -p "$XB/bin" "$XB/envs" "$XB/slots" "$XB/apps" \
         "$XB/geo" "$XB/proxy" "$XB/logs" "$XB/data"
chmod 700 "$XB"

# ---- 2. 二进制 ----
cp -f "$SRC/bin/xiaoba-daemon" "$XB/bin/xiaoba-daemon"
cp -f "$SRC/xiaoba-cli"        "$XB/bin/xiaoba-cli"
chmod 755 "$XB/bin/xiaoba-daemon" "$XB/bin/xiaoba-cli"

echo "已安装:"
ls -l "$XB/bin"

# ---- 3. 模板 ----
[ -d "$SRC/templates/geo" ]   && cp -f "$SRC"/templates/geo/*.json   "$XB/geo/"   2>/dev/null || true
[ -d "$SRC/templates/proxy" ] && cp -f "$SRC"/templates/proxy/*.json "$XB/proxy/" 2>/dev/null || true

# ---- 4. 旧版清理（v1 遗留的模块，如果存在就移除）----
if [ -d /data/adb/modules/xiaoba ]; then
  echo ""
  echo "检测到旧版 v1 模块，正在移除（防止历史遗留挂载）..."
  # 先解掉可能存在的遗留挂载
  grep -E ' /data/(user|data)/' /proc/mounts 2>/dev/null | while read dev mnt _; do
    case "$dev" in
      */data/adb/xiaoba/*|*/data/adb/modules/xiaoba/*)
        umount -l "$mnt" 2>/dev/null && echo "  已解绑 $mnt"
        ;;
    esac
  done
  rm -rf /data/adb/modules/xiaoba
  echo "  旧模块已移除"
fi

# ---- 5. 自启（可选）----
if [ "$AUTOSTART" = "1" ]; then
  echo ""
  echo "启用开机自启（写入 /data/adb/service.d）..."
  mkdir -p /data/adb/service.d
  cat > /data/adb/service.d/xiaoba.sh <<'EOS'
#!/system/bin/sh
XB=/data/adb/xiaoba
# 清理历史遗留挂载（防线）
grep -E ' /data/(user|data)/' /proc/mounts 2>/dev/null | while read dev mnt _; do
  case "$dev" in */xiaoba/*) umount -l "$mnt" 2>/dev/null;; esac
done
# 等系统完全启动
i=0
while [ $i -lt 120 ]; do
  [ "$(getprop sys.boot_completed)" = "1" ] && break
  sleep 2
  i=$((i+1))
done
sleep 5
pkill -f xiaoba-daemon 2>/dev/null
sleep 1
$XB/bin/xiaoba-daemon -f >/dev/null 2>&1 &
EOS
  chmod 755 /data/adb/service.d/xiaoba.sh
  echo "  已写入 /data/adb/service.d/xiaoba.sh"
  echo "  （这是 KernelSU/Magisk 通用的 service.d，不是模块，随时删掉即停用）"
fi

echo ""
echo "== 安装完成 =="
echo ""
echo "启动引擎："
echo "  su -c '$XB/bin/xiaoba-daemon -f &'"
echo ""
echo "验证："
echo "  su -c '$XB/bin/xiaoba-cli ping'"
echo ""
echo "网页界面（手机浏览器打开）："
echo "  http://127.0.0.1:9377"
echo ""