# M68 P1-6 视觉增强：壁纸 Crossfade

日期：2026-12-10
组件：`kernel/shared/desktop/hpdesk.c`

## 结论

壁纸切换时只对**壁纸层**做 16 帧交叉淡化，窗口、文字、图标始终使用新帧绘制，不参与混合。

## 实现要点

- `WP_FADE_FRAMES=16`，`g_wp_fade_old` 接管旧壁纸缩放缓存的全部权。
- `hs_wp_fade_begin()` 在 `hs_wallpaper_cycle()` 开头保存旧缓存；新壁纸重建 `g_wp_cache`。
- `hs_wp_fade_apply()` 位于 `hs_wallpaper_render()` 的 PNG 与渐变分支末尾，按递减 alpha 叠旧缓存。
- `hs_anim_active()` 在淡化期间返回 1，保证桌面持续重绘。
- 仅当旧选择为 PNG 且缓存高度等于屏幕高度时启用；否则直接切新壁纸。

第一版曾对全屏帧缓冲做 1/2 降采样混合，导致整屏文字变糊（`work/m68_fade_mid1.png`），已废弃。本目录证据均来自修正后的“只淡化壁纸层”版本。

## 证据

- `m68_fade_fast_2.png`：中间帧，蓝/橙壁纸混合，Settings 文字完全清晰。
- `m68_fade_fast_3.png`：偏橙中间帧，文字清晰。
- `m68_fade_fast_6.png`：淡化结束，落到 Dusk 壁纸。
- `m68_v068_settings_zh_dock.png`：0.68.0 镜像中文 Settings 系统页 + Dock 展开，系统版本显示 0.68.0。

串口当时输出：

```
[WALLPAPER] sel=3 fade=1
[WALLPAPER] fade done
```

## 范围说明

本轮只完成壁纸 Crossfade。P1-6 里的图标字体仍只有顶栏/控制中心为矢量，Dock 彩色图标仍为位图；该欠账保留到后续版本，不在 `0.68.0` 内声称“图标字体全量完成”。
