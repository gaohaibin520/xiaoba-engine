#!/system/bin/sh
# ================================================================
# Xiaoba 环境引擎 - 安装脚本（组件：customize.sh）
# ================================================================
# 本模块的定位：装引擎 + 提供开机自启（可关）。
#
# 明确不做的事：
#   ✗ 不改任何系统属性（不 resetprop）
#   ✗ 不挂载任何目录（不 mount --bind）
#   ✗ 不碰任何 App 的数据目录
#
# 做的事：
#   1. 把引擎二进制拷到 /data/adb/xiaoba/bin
#   2. 建目录结构
#   3. 铺定位/代理模板
#   4. 清理旧版残留（含上次事故的遗留挂载）
#   5. 首次安装默认开启开机自启（写 /data/adb/xiaoba/autostart）
#      已有这个文件则尊重用户选择，不覆盖
#
# 自启开关随时可在「KernelSU 管理器 → 模块 → Xiaoba → 打开」里拨动。
# ================================================================

SKIPUNZIP=0

XB=/data/adb/xiaoba
[ -z "$MODPATH" ] && MODPATH="${1:-${MODPATH}}"
[ -z "$MODPATH" ] && MODPATH="/data/adb/modules/xiaoba_engine"

# ---- 兜底定义：独立运行时（被 update-binary 用 sh 调用）也能用 ----
if ! command -v ui_print >/dev/null 2>&1; then
  ui_print() {
    if [ -n "$OUTFD" ] && [ -e "/proc/self/fd/$OUTFD" ]; then
      echo -e "ui_print $1\nui_print" >> "/proc/self/fd/$OUTFD"
    else
      echo "$1"
    fi
  }
fi

ui_print "- Xiaoba 引擎 v2.2.4 安装"

# ---- 1. 目录结构 ----
mkdir -p "$XB/bin" "$XB/envs" "$XB/slots" "$XB/apps" \
         "$XB/geo" "$XB/proxy" "$XB/logs" "$XB/data" 2>/dev/null
chmod 700 "$XB" 2>/dev/null

# ---- 2. 清理旧版 v1 遗留 ----
# 上次 v1 用过 mount --bind 到 /data/user/0，必须先解绑再删
OLD_MOD=/data/adb/modules/xiaoba
if [ -d "$OLD_MOD" ]; then
  ui_print "- 检测到旧版 v1 模块残留"
  grep -E ' /data/(user|data)/' /proc/mounts 2>/dev/null | while read dev mnt rest; do
    case "$dev" in
      */xiaoba/*)
        umount -l "$mnt" 2>/dev/null && ui_print "  已解绑遗留挂载 $mnt"
        ;;
    esac
  done
  rm -rf "$OLD_MOD" 2>/dev/null
  ui_print "  旧模块已移除"
fi

# 也清一次任何指向旧槽位的挂载
grep -E ' /data/(user|data)/' /proc/mounts 2>/dev/null | while read dev mnt rest; do
  case "$dev" in
    */data/adb/xiaoba/*)
      umount -l "$mnt" 2>/dev/null && ui_print "  已解绑遗留挂载 $mnt"
      ;;
  esac
done

# ---- 3. 安装二进制 ----
BINDIR="$MODPATH/payload/bin"
if [ -f "$BINDIR/xiaoba-daemon" ]; then
  cp -f "$BINDIR/xiaoba-daemon" "$XB/bin/xiaoba-daemon"
  chmod 755 "$XB/bin/xiaoba-daemon"
  ui_print "- 已安装 xiaoba-daemon"
else
  ui_print "! 警告：payload/bin/xiaoba-daemon 不存在"
fi

if [ -f "$MODPATH/payload/xiaoba-cli" ]; then
  cp -f "$MODPATH/payload/xiaoba-cli" "$XB/bin/xiaoba-cli"
  chmod 755 "$XB/bin/xiaoba-cli"
  ui_print "- 已安装 xiaoba-cli"
fi

# ---- 4. 模板 ----
for d in geo proxy; do
  if [ -d "$MODPATH/payload/templates/$d" ]; then
    cp -f "$MODPATH/payload/templates/$d"/*.json "$XB/$d/" 2>/dev/null
    ui_print "- 已铺入 $d 模板"
  fi
done

# ---- 5. 版本标记 ----
echo "2.2.4" > "$XB/version"
date > "$XB/installed_at" 2>/dev/null

# ---- 6. 结果 ----
ui_print " "
ui_print "- 安装完成"
ui_print "- 引擎位置：$XB/bin/xiaoba-daemon"
ui_print "- 开机自启默认已开启，可在模块界面一键关掉"
ui_print " "
ui_print "手动启动："
ui_print "  su -c '$XB/bin/xiaoba-daemon -f > /dev/null 2>&1 &'"
ui_print " "
ui_print "验证："
ui_print "  su -c '$XB/bin/xiaoba-cli ping'"
ui_print " "
ui_print "网页界面：http://127.0.0.1:9377"
ui_print "- 打开后是 App 列表，选 App → 新建环境 → 登录 → 保存 → 一键切换"
ui_print " "

# ---- 设置权限（Magisk 有 set_perm_recursive，KernelSU 可能没有，做一次兜底）----
# 注意：必须先批量设权限，再单独给可执行文件补 +x，否则会被覆盖
if command -v set_perm_recursive >/dev/null 2>&1; then
  set_perm_recursive "$MODPATH" 0 0 0755 0644 2>/dev/null
fi

chmod -R 755 "$MODPATH" 2>/dev/null
find "$MODPATH" -type f -exec chmod 644 {} \; 2>/dev/null

# 可执行文件显式 +x（放在最后，确保不被覆盖）
chmod 755 "$MODPATH/customize.sh"                     2>/dev/null
chmod 755 "$MODPATH/service.sh"                       2>/dev/null
chmod 755 "$MODPATH/action.sh"                        2>/dev/null
chmod 755 "$MODPATH/payload/xiaoba-cli"               2>/dev/null
chmod 755 "$MODPATH/payload/bin/xiaoba-daemon"        2>/dev/null
chmod 755 "$MODPATH/META-INF/com/google/android/update-binary" 2>/dev/null

# 目标位置的可执行位也要确保
chmod 755 "$XB/bin/xiaoba-daemon" "$XB/bin/xiaoba-cli" 2>/dev/null

# ---- 7. 开机自启开关 ----
# 首次安装（或用户之前从没动过开关）→ 默认开启
# 已经有这个文件 = 用户之前设过，尊重现状，不覆盖
if [ -f "$XB/autostart" ]; then
  ui_print "- 开机自启：保持你上次的设置（已开启）"
elif [ -f "$XB/autostart.off" ]; then
  ui_print "- 开机自启：保持你上次的设置（已关闭）"
else
  echo on > "$XB/autostart"
  ui_print "- 开机自启：已默认开启"
fi

# ---- 8. webroot + action.sh 权限（供 KernelSU 模块页按钮使用）----
if [ -d "$MODPATH/webroot" ]; then
  chmod -R 755 "$MODPATH/webroot" 2>/dev/null
  find "$MODPATH/webroot" -type f -exec chmod 644 {} \; 2>/dev/null
  ui_print "- 已部署模块界面（含自启开关）"
fi

# action.sh 让模块卡片上出现【操作】按钮，点一下直接打开操作界面
if [ -f "$MODPATH/action.sh" ]; then
  chmod 755 "$MODPATH/action.sh" 2>/dev/null
  ui_print "- 已启用【操作】按钮（点一下直达操作界面）"
fi

# ---- 最终自检 ----
if [ -x "$XB/bin/xiaoba-daemon" ]; then
  ui_print "- 自检通过：引擎可执行"
else
  ui_print "! 警告：引擎缺少执行权限，请手动 chmod 755 $XB/bin/xiaoba-daemon"
fi

ui_print " "
ui_print "- 开关自启 / 启动引擎 / 看状态："
ui_print "    KernelSU 管理器 → 模块 → Xiaoba → 打开"
ui_print "  或命令行："
ui_print "    touch $XB/autostart   # 开"
ui_print "    rm -f $XB/autostart   # 关"
ui_print " "

exit 0