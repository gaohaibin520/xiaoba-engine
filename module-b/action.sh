#!/system/bin/sh
# ================================================================
# Xiaoba 引擎模块 - 操作按钮脚本（action.sh）
# ================================================================
# 这个文件被 KernelSU 管理器识别后，模块卡片上会出现【操作 / Action】按钮。
# 点那个按钮 = 管理器执行本脚本。
#
# 本脚本干三件事，顺序不能反：
#   1. 引擎没在跑 → 先拉起来（否则打开的网页是打不开的）
#   2. 等一下端口就绪（最多 3 秒）
#   3. am start 用浏览器打开 http://127.0.0.1:9377 —— 就是操作界面
#
# 为什么用 am start 而不是再写一个 App：
#   引擎本身就是个本地 HTTP 服务，浏览器直接打开就是完整界面，
#   不用装第二个 APK、不用申请任何权限，点一下从模块直达界面。
#
# 为什么一定要 exit 0：
#   管理器会把脚本输出贴出来，非 0 退出会让模块卡片显示错误，
#   影响下次开机时该模块的判断，所以永远成功退出。
# ================================================================

XB=/data/adb/xiaoba
DAEMON="$XB/bin/xiaoba-daemon"
URL="http://127.0.0.1:9377/"
LOG="$XB/logs/boot.log"

mkdir -p "$XB/logs" 2>/dev/null

echo "=============================="
echo " Xiaoba 环境引擎"
echo "=============================="
echo ""

# ---- 1. 引擎没起来就先起 ----
PID=$(pidof xiaoba-daemon 2>/dev/null)
if [ -z "$PID" ]; then
  if [ -x "$DAEMON" ]; then
    echo "- 引擎未运行，正在启动…"
    nohup "$DAEMON" -d >/dev/null 2>&1 &
    # 轮询端口，最多 3 秒
    i=0
    while [ $i -lt 30 ]; do
      if "$DAEMON" --client ping 2>/dev/null | grep -q '"ok"'; then
        break
      fi
      sleep 0.1
      i=$((i+1))
    done
    PID=$(pidof xiaoba-daemon 2>/dev/null)
    echo "[$(date)] action: started pid=$PID" >> "$LOG" 2>/dev/null
  else
    echo "! 引擎不存在：$DAEMON"
    echo "  请重新刷入模块"
  fi
else
  echo "- 引擎已在运行（pid=$PID）"
fi

VER=$(cat "$XB/version" 2>/dev/null)
[ -z "$VER" ] && VER="?"
PID=$(pidof xiaoba-daemon 2>/dev/null)
if [ -n "$PID" ]; then
  echo "- 状态：运行中  pid=$PID  v$VER"
else
  echo "- 状态：未运行"
fi
echo ""

# ---- 2. 打开操作界面 ----
if [ -n "$PID" ]; then
  echo "- 正在打开操作界面 $URL"
  # --user 0 限定主用户；带上 --activity-clear-top 避免叠一堆同样的标签页
  am start --user 0 -a android.intent.action.VIEW -d "$URL" \
      -f 0x10000000 >/dev/null 2>&1
  if [ $? -ne 0 ]; then
    echo "! 自动打开失败，请手动在浏览器输入："
    echo "    $URL"
  fi
else
  echo "! 引擎没起来，界面暂时打不开。手动试试："
  echo "    su -c '$DAEMON -d'"
  echo "    然后浏览器访问 $URL"
fi

echo ""
echo "------------------------------"
echo " 自启开关文件：$XB/autostart"
echo " 开：touch $XB/autostart"
echo " 关：rm -f $XB/autostart"
echo "------------------------------"

exit 0