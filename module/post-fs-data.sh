#!/system/bin/sh
# 早期挂载阶段：目录准备（改机属性由 daemon 在切环境时用 resetprop 实时写入）

MODDIR=${0%/*}
XB=/data/adb/xiaoba

mkdir -p $XB/envs $XB/slots $XB/apps $XB/geo $XB/proxy $XB/logs
chmod 700 $XB 2>/dev/null
chmod 755 $MODDIR/bin 2>/dev/null
chmod 755 $MODDIR/xiaoba-cli 2>/dev/null

# active_* 文件权限，允许 LSPosed 侧各 App 读取
for f in active_fp active_geo active_net active.env; do
  [ -f "$XB/$f" ] && chmod 644 "$XB/$f"
done

exit 0