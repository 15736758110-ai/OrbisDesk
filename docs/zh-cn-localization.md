# OrbisDesk 简体中文汉化说明

本分支 `zh-cn` 在上游 `dev`（17f3f2d）基础上做简体中文本地化，分两批落地。

## 范围

### 第一批（stb_truetype 原生 UI）
- Steam 大画面界面：`steam_bp.cpp`、`steam_bigpicture.inc.cpp`、`steam_bigpicture_state.inc.cpp`、`steam_client.cpp`、`steam_emu.cpp`、`steam_install.cpp`、`steam_nonsteam_ui.inc.cpp`、`steam_s3.cpp`、`steam_storage.cpp`、`steam_storage_ui.inc.cpp`、`steam_valve_client.cpp`、`orbis_steam_open.c`。
- Epic：`epic_ui.inc.cpp`、`epic_account.cpp`、`epic_details.cpp`、`epic_install.cpp`。
- GOG：`gog_ui.inc.cpp`、`gog_account.cpp`、`gog_details.cpp`、`gog_install.cpp`、`gog_signin.cpp`。
- 字体：子集化 Noto Sans SC（glyf 轮廓），在仓库内以纯 ASCII 的 base64 分片存放于 `assets/fonts/orbis-cjk.b64-*`，哈希记在 `assets/fonts/orbis-cjk.lock.json`；构建时由 `tools/wine_fonts.py` 的 `stage_cjk_font` 解码还原为 `drive_c/windows/Fonts/orbis-cjk.ttf` 并在注册表登记。`steam_ui.c` 的 `load_fonts` 优先加载该 CJK 字体，Tahoma 保留为拉丁回退。

### 第二批（覆盖层点阵引擎，尚未落地）
- 原生覆盖层 `hw_overlay.c` 的手写 5×7 点阵不支持中文，需改造为可渲染 CJK（接 stb_truetype + 内嵌 CJK 字体，或内嵌子集点阵），再翻译约 292 个覆盖层字符串并加 zh 语言列（枚举 / lang_words / lang_names / lang_codes / 配置解析）。

## 保留英文（不纳入汉化）
- 后台调试日志（`note(...)`、`trace_note(...)`、`summary`、`stderr`）、include 路径、配置键名、DLL 名、注册表属性名、URL 查询串、错误码与状态枚举、游戏名、语言原名、按键标识（L1/R1/OPTIONS/X/O 等）。
- 第三方内置程序界面（VLC、SeaMonkey、内置 Steam 客户端本体、ReactOS 纸牌），其代码不在本仓库内。

## 构建
- fork 仓库由 OWNER 在 Actions 页面手动触发 `product-release`（workflow_dispatch），从本分支跑纯构建，不需要合并到 main。
- 若 fork 新建仓库 Actions 默认关闭，需先在 Actions 页 Enable workflows。
- 首次构建可能暴露问题，按 CI 日志迭代；中文显示效果需真机截图复核。
