# OrbisDesk 简体中文汉化说明

[English](zh-cn-localization.md) | [Español](zh-cn-localization-es.md)

本分支 `zh-cn` 在上游 `dev`（17f3f2d）基础上做简体中文本地化，分三批落地。

## 范围

### 第一批（stb_truetype 原生 UI）
- Steam 大画面界面：`steam_bp.cpp`、`steam_bigpicture.inc.cpp`、`steam_bigpicture_state.inc.cpp`、`steam_client.cpp`、`steam_emu.cpp`、`steam_install.cpp`、`steam_nonsteam_ui.inc.cpp`、`steam_s3.cpp`、`steam_storage.cpp`、`steam_storage_ui.inc.cpp`、`steam_valve_client.cpp`、`orbis_steam_open.c`。
- Epic：`epic_ui.inc.cpp`、`epic_account.cpp`、`epic_details.cpp`、`epic_install.cpp`。
- GOG：`gog_ui.inc.cpp`、`gog_account.cpp`、`gog_details.cpp`、`gog_install.cpp`、`gog_signin.cpp`。
- 字体：子集化 Noto Sans SC（glyf 轮廓），在仓库内以纯 ASCII 的 base64 分片存放于 `assets/fonts/orbis-cjk.b64-*`，哈希记在 `assets/fonts/orbis-cjk.lock.json`；构建时由 `tools/wine_fonts.py` 的 `stage_cjk_font` 解码还原为 `drive_c/windows/Fonts/orbis-cjk.ttf` 并在注册表登记。`steam_ui.c` 的 `load_fonts` 优先加载该 CJK 字体，Tahoma 保留为拉丁回退。

### 第二批（覆盖层点阵引擎，已落地）
- 覆盖层是裸机手写 5×7 点阵（`native/hw_overlay.c` 的 `text()` / `text_small()` / `wrapped()`），画不了中文。改造方式：不引入 TrueType 运行时，直接把中文栅格化成 **16×16 点阵**编进 `native/hw_text_cjk.h`（`tools/gen-hw-cjk.py` 从源码字符串里收集实际用字生成，当前 432 字形，约 72 KB）。
- 引擎改动：`next_char()` 支持 3 字节 UTF-8；`text()` / `text_small()` 遇到 CJK 走 `hw_cjk_find()` 查点阵绘制，一个字 17 像素宽（拉丁仍是 6×scale / 9）；`text_width()` 改为按像素累加（CJK 17、拉丁 6×scale），居中/右对齐据此计算；`wrapped()` 由"按字符数换行"改为"按像素宽度换行"，中文可在任意字间断行。
- 语言列：`LANGS` 增加 `LANG_ZH`（`lang=zh`），`lang_words/lang_names/lang_codes` 与 `map_labels` 补第 8 列；`strings[LANG_ZH]` 覆盖全部 **292** 个键，与英文列一一对应。
- 字体来源 Noto Sans CJK SC Bold（SIL OFL 1.1），只收录实际用字；数据以 C 数组随源码编译，不新增运行时依赖，也不进 Wine 前缀。

### 第三批（来宾端 Wine 弹窗 + 覆盖层零散英文）
- 来宾端 Wine 的 `MessageBox` 弹窗（32 位程序无法在桌面打开、内存地址冲突、需单独重启运行、程序已打开等 8 处）原本只有 ES/EN/PT/FR/DE/IT/TR 七种文本。改法：`tools/build-guest-hw.py` 里的补丁把 `ps4_ui_lang()` 的语言码表扩到 8 个（追加 `zh`）、`PS4_UI` 宏由 7 参改为 8 参，并给每处弹窗补一段简体中文；覆盖层在 `SYSTEM > LANGUAGE` 选「简体中文」时写入 `lang=zh`，来宾弹窗即自动改用中文。未选语言或旧配置仍回落英文。
- 覆盖层零散英文：DLL 覆盖页的行标签 `PRESET` 改为「预设」。
- 覆盖层 HUD（MangoHud 风格读数）的 `GPU / CPU / VRAM / RAM / Frametime / min / max` 保持英文：HUD 行距只有 9 像素，16×16 中文字模会压到下一行；这些是技术读数而非选项，按上述边界保留。
- 开发自检程序（`native/hardware_boot.c`、`native/pop_separate_window.h`，分别由 `tools/build-hardware-boot.py`、`tools/build-pop-wine-child.py` 单独构建，不随正式应用发布）仍是 5×7 英文字模的调试画面，不纳入汉化。


## 保留英文（不纳入汉化）
- 后台调试日志（`note(...)`、`trace_note(...)`、`summary`、`stderr`）、include 路径、配置键名、DLL 名、注册表属性名、URL 查询串、错误码与状态枚举、游戏名、语言原名、按键标识（L1/R1/OPTIONS/X/O 等）。
- 第三方内置程序界面（VLC、SeaMonkey、内置 Steam 客户端本体、ReactOS 纸牌、winecfg / regedit 等 Wine 自带 GUI），其代码不在本仓库内。
- 开发自检画面与覆盖层 HUD 技术读数（见第三批说明）。

## 构建
- fork 仓库由 OWNER 在 Actions 页面手动触发 `product-release`（workflow_dispatch），从本分支跑纯构建，不需要合并到 main。
- fork 的 Actions 默认被停用：`GET /repos/{owner}/{repo}/actions/workflows` 返回空列表，`workflow run` 报 "could not find any workflows"，GitHub 只提供 Actions 页的 "I understand my workflows, go ahead and enable them" 按钮，REST 没有对应开关（`actions/permissions` 已是 enabled=true 也不生效）。
- 不点按钮也能跑 CI 的办法：把分支推到一个 **非 fork** 仓库（fork 才会被停用）。注意 `git push` 含 `.github/workflows/*` 的动作需要 `workflow` 作用域，只带 `repo` 的令牌会被拒（"refusing to allow an OAuth App to create or update workflow ... without workflow scope"）；可先用不含工作流的快照提交建库，再通过具备该作用域的接口补上工作流文件。
- `PR checks` 的 `metadata` 与 `host` 任务不依赖 PR 上下文，`workflow_dispatch` 也会跑（`Matrix scope`、`Steam`、`Platform matrix` 只在 PR 时执行），因此可用来做"改动是否破坏构建脚本/文档/主机测试"的快速验证；完整产物构建要跑 `product-release`，耗时以小时计。
- 首次构建可能暴露问题，按 CI 日志迭代；中文显示效果需真机截图复核。
