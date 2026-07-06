# wemeet-cursor-hook

解决 niri 下 flatpak 腾讯会议 3.26.10.401 共享屏幕时无法绘制鼠标的问题


临时运行

```bash
HOOK_DIR="$HOME/.local/share/wemeet-cursor-hook"

flatpak run \
  --filesystem="$HOOK_DIR:ro" \
  --env=LD_PRELOAD="$HOOK_DIR/libwemeet-cursor-hook.so" \
  com.tencent.wemeet
```

override
```bash
HOOK_DIR="$HOME/.local/share/wemeet-cursor-hook"

flatpak override --user \
  --filesystem="$HOOK_DIR:ro" \
  --env=LD_PRELOAD="$HOOK_DIR/libwemeet-cursor-hook.so" \
  com.tencent.wemeet

flatpak override --user --show com.tencent.wemeet
```
