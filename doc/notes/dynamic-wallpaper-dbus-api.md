# 壁纸设置 DBus 接口（含视频动态壁纸）

gxde-desktop-panel 在会话总线上注册 `com.deepin.dde.desktop` 服务
（`/com/deepin/dde/desktop`，接口名同服务名），任何程序都可以通过它设置桌面壁纸，
包括视频动态壁纸。服务未运行时会被 dbus 自动激活
（`/usr/share/dbus-1/services/com.deepin.dde.desktop.service`）。

> 桌面右键"壁纸与屏保"打开的壁纸选择器(gxde-wallpaper-chooser)同样支持视频壁纸：
> 视频会出现在列表末尾（扫描 /usr/share/wallpapers 等常规壁纸目录），
> 点击即在桌面上实时预览播放，选择"Only desktop"并关闭选择器后生效；
> 视频项没有"Only lock screen"按钮（锁屏壁纸不支持视频）。

## 方法

### SetDynamicWallpaper(path: String) -> Bool

设置视频动态壁纸（手动设置/持久化路径）。`path` 支持本地绝对路径和 `file://` URL。

- 支持所有 GStreamer/FFmpeg 能解码的视频格式（mp4/webm/mkv/...）
- 文件放置与 100 MiB 阈值（`100 * 1024 * 1024` 字节；库内文件优先，与
  daemon/chooser 顺序一致）：
  - 已在壁纸库内（不论大小，含 `>= 100 MiB`）：不复制；刷新 mtime 并执行保留策略清理，
    返回/记录库内路径
  - 库外 `< 100 MiB`：拷贝到壁纸库
    （`~/.config/deepin/dde-daemon/appearance/custom-wallpapers/`），
    防止源文件在可移动设备上、拔出后丢失；复用已有库内文件时刷新 mtime；
    拷贝/复用后按保留策略清理壁纸库
  - 库外 `>= 100 MiB`：不复制，直接引用原文件 canonical 路径
    （`DynamicWallpaper()` 返回原路径）；源文件移动/删除后不可恢复；
    不触发壁纸库清理
- 无论是否拷贝，都会把当前视频路径写入
  `~/.config/GXDE/dde-file-manager/dynamicWallpaper`，面板重启/重新登录后自动恢复播放
  （恢复的是写入配置的库内路径或原路径）
- 不调用 deepin-daemon 的 `Appearance.Set`/`Prepare`，不会经由 daemon 拷贝文件
- `path` 传空串则停用动态壁纸，回退到静态壁纸
- 文件不存在、不可读或不是视频（MIME 不以 `video/` 开头）时返回 false
- 解码失败（文件损坏、缺解码器等）时自动回退到静态壁纸并保留配置

```bash
# 设置
gdbus call --session --dest com.deepin.dde.desktop \
    --object-path /com/deepin/dde/desktop \
    --method com.deepin.dde.desktop.SetDynamicWallpaper "/home/user/bg.mp4"
# 停用
gdbus call --session --dest com.deepin.dde.desktop \
    --object-path /com/deepin/dde/desktop \
    --method com.deepin.dde.desktop.SetDynamicWallpaper ""
```

### SetDynamicWallpaperTransient(path: String) -> Bool

非持久化（轮播/临时切换）视频动态壁纸。与 `SetDynamicWallpaper` 的区别是
**不调用** `persistWallpaperToLibrary`，不向 custom-wallpapers 拷入任何文件，
只引用原文件：

- `path` 支持本地绝对路径和 `file://` URL；按文件内容 MIME 校验为 `video/*`
- `m_dynamicWallpaper` 使用原始 canonical 路径；`DynamicWallpaper()` 返回该原路径
- 仍写 `~/.config/GXDE/dde-file-manager/dynamicWallpaper`（原路径），
  以便面板重启后恢复当前视频
- 立即启动/更新播放、`m_videoFailed = false`，并发出
  `DynamicWallpaperChanged(original path)`；播放失败由既有错误处理回退静态壁纸
- 不触发 custom-wallpapers 清理；`path` 传空串则停用动态壁纸
- 校验失败（不存在/不可读/非视频）返回 false 且不改变现状

### DynamicWallpaper() -> String

查询当前动态壁纸的完整路径；未启用时返回空串。
手动持久化时，已在库内或库外 `< 100 MiB` 拷贝/复用的视频返回库内路径；
库外 `>= 100 MiB` 大视频与 `SetDynamicWallpaperTransient` 返回原始路径。

### SetWallpaper(path: String) -> Bool

设置静态壁纸（手动设置/持久化路径），参数支持本地路径和 `file://` URL：

- 文件放置遵循 `persistWallpaperToLibrary`（库内文件优先）：
  - 已在壁纸库内（含 `>= 100 MiB` 大文件）：不复制；先刷新 mtime 并执行保留策略清理；
    `< 100 MiB` 走下方持久化流程，`>= 100 MiB` 跳过 `Appearance.Set` 改走 transient
    静态应用
  - 库外 `< 100 MiB`：与壁纸选择器行为一致，拷贝/复用入库后同时写入
    `com.deepin.daemon.Appearance` 守护进程与 GSettings
    （`com.deepin.dde.appearance backgroundUris`）；成功后动态壁纸自动停用，
    并在拷贝/写入引用后按保留策略清理 custom-wallpapers
  - 库外 `>= 100 MiB`：不复制、不触发清理，且不调用 deepin-daemon `Appearance.Set`
    （避免旧版 daemon 的 `Prepare` 绕过阈值把大文件拷入壁纸库），改用 transient 的
    静态应用逻辑：停用动态壁纸、写 `background-uris[0]`、尽力同步 `com.deepin.wm`
    （flakewm 等不支持时忽略），并立即刷新面板；只引用原文件
- 文件不存在/不可读/非图片等校验失败返回 false（`>= 100 MiB` 文件走 transient 校验）

### SetWallpaperTransient(path: String) -> Bool

非持久化（轮播/临时切换）静态壁纸：

- `path` 支持本地绝对路径和 `file://` URL；校验存在、可读、常规文件，
  并按文件内容 MIME 校验为 `image/*`（拒绝视频/非图片，返回 false 并告警）
- **不调用** `persistWallpaperToLibrary`，不向 custom-wallpapers 写文件，不触发清理
- 先尝试写 gsettings `com.deepin.dde.appearance` 的 `background-uris[0]` 为原文件
  `file://` URI（保留其它工作区项）；只有写入成功后才执行后续状态变更
- 写入成功后停用当前动态壁纸：停止播放并清除 `dynamicWallpaper` 配置
  （即使当前静态图与新图相同、视频仍在播，也会确保视频停止且配置被清除）
- X11 兼容：若 `com.deepin.wm` 可用，尽力调用
  `SetCurrentWorkspaceBackground(uri)` 同步给 WM（带 500ms 超时；flakewm 等
  无此方法时忽略）；不调用 deepin-daemon `Appearance.Set`（避免 Prepare 复制）
- 立即更新面板内部 `currentWallpaper`/`backgroundPixmap` 并刷新
  （即使 `background-uris` 值未变化或视频刚停止）
- 校验失败、GSettings schema 缺失或 gsettings 写入（`trySet`）失败时记录错误并返回
  false，且不改变当前动态壁纸、WM 与面板显示等任何状态

## 自定义壁纸库保留策略（Custom wallpapers retention v1）

目录：`$XDG_CONFIG_HOME/deepin/dde-daemon/appearance/custom-wallpapers`
（默认 `~/.config/deepin/dde-daemon/appearance/custom-wallpapers`）。

- 管理对象：目录顶层常规文件中的图片/视频（扩展名白名单：
  jpg/jpeg/png/bmp/tiff/tif/gif + mp4/mkv/webm/avi/mov/m4v/mpg/mpeg/wmv/flv/ts/3gp/ogv）；
  不删除目录、符号链接或未知文件
- 上限：10 个受管理文件（图片+视频合计）
- 永不自动清理（pinned）：
  1. gsettings `com.deepin.dde.appearance background-uris` 中所有本地路径
  2. `~/.config/GXDE/dde-file-manager/dynamicWallpaper` 指向的当前视频（trim 后存在）
  3. `~/.config/GXDE/gxde-wallpaper-chooser/categories.json` 中位于壁纸库内的路径
  4. 本次持久化/本次 keep 路径
- 非 pinned 文件按 mtime 从旧到新排序删除；在总数不超过 10（pinned 数量超过 10 时
  不再保留任何非 pinned）的前提下保留最新的，删除超出部分
- 复用到已有库内文件时刷新 mtime，使最近使用的不被淘汰
- 删除失败只记录 warning，不阻断调用方

触发时机：

- `persistWallpaperToLibrary`：库内文件（含 `>= 100 MiB` 大文件）先刷新 mtime 并执行
  retention；库外 `< 100 MiB` 拷贝/复用库内文件后执行 retention；库外 `>= 100 MiB`
  不复制、不触发 retention；系统壁纸路径不拷贝；
- `SetWallpaper` 写入引用后：仅当文件位于壁纸库内（含库内大文件）时触发；
- `SetDynamicWallpaper` 写入 `dynamicWallpaper` 配置后：仅当文件位于壁纸库内
  （含库内大文件）时触发；
- `FileUtils` 的持久化/大文件防御路径共用同一 helper。

`SetWallpaperTransient` / `SetDynamicWallpaperTransient` 不拷贝，也不触发清理；
库外 `>= 100 MiB` 的大文件同样不复制、不触发清理；库内已有大文件仍刷新 mtime 并受
retention 管理。

## 100 MiB 大小阈值

`WallpaperUtils::persistWallpaperToLibrary` 先判断文件是否已在壁纸库内（与
daemon/chooser 顺序一致）：

- 已在库内（不论大小，含 `>= 100 MiB`）：不复制，刷新 mtime 并执行 retention，
  返回库内路径（不受阈值影响）
- 库外 `>= 100 * 1024 * 1024` 字节：不复制，直接返回 canonical 原路径，不触发 retention
- 库外 `< 100 MiB`：拷贝/复用入库，执行 retention，返回库内路径

面板侧对大文件做了防御，避免旧版 deepin-daemon 的 `Prepare` 绕过阈值：

- `Desktop::SetWallpaper`：`>= 100 MiB` 文件（库外大文件或库内大文件）跳过
  `Appearance.Set`，复用 transient 静态逻辑（停视频 + 写 `background-uris[0]` +
  尽力同步 WM），写入库内或原文件 URI；库内大文件已先刷新 mtime 并执行 retention；
  库外大文件只引用原文件。`< 100 MiB` 文件保持原持久化流程（库内文件刷新 mtime +
  retention；库外文件拷贝/复用 + `Appearance.Set` + gsettings 兜底）
- `FileUtils::setBackground`：X11 分支 `>= 100 MiB` 优先调用面板
  `SetWallpaperTransient`；面板不可用/调用失败时兜底直接写 gsettings（同样不拷贝）；
  Wayland 分支本来就直写 gsettings（持久化 helper 同样库内优先）；锁屏 override 保持同步：
  优先调用 gxde-lock 2.x 的 `top.gxde.Lock.SetLockWallpaperOverride`（同时保存
  `~/.local/share/gxde-lock/lock-wallpaper-override` 并转发 gxdm），仅在该服务不可用时
  回退旧 gxdm 的 `top.gxde.DisplayManager.SetLockWallpaperOverride`；桌面面板内嵌旧选择器
  的锁屏同步同一顺序
- `SetDynamicWallpaper`：从不调用 daemon；`dynamicWallpaper` 配置写入 persist 的结果
  （库内文件/库外 `< 100 MiB` 为库内路径，库外 `>= 100 MiB` 为原路径）并播放该路径

## 手动壁纸原始路径标记（lastWallpaperSource.json）

用途：供壁纸轮播插件方案 A 在手动静态/动态壁纸设置后自动加入当前分类/文件夹，
并使用原始文件（或软链接）而非 custom-wallpapers 的 md5 缓存，保留原始文件名。

- 文件：`$HOME/.config/GXDE/dde-file-manager/lastWallpaperSource.json`
  （与 `dynamicWallpaper` 同目录，固定 `$HOME/.config`，不跟随 `XDG_CONFIG_HOME`；
  目录不存在时自动创建）
- 写入方式：`QSaveFile` 原子覆盖写，最近一次手动设置生效；失败只告警，不阻断壁纸设置
- JSON：`{"version":1,"path":"<原始 canonical 绝对路径>","kind":"image"|"video","updated":<unix ms>}`
- 写入点（仅手动桌面设置）：
  - `SetWallpaper`：persist 前记录传入原路径 `kind=image`（文件需存在且有效；
    `>= 100 MiB` 大文件、库内复用也记录原始 canonical 路径）
  - `SetDynamicWallpaper`：persist 前记录传入原路径 `kind=video`
    （`>= 100 MiB` 大文件、库内复用也记录原始 canonical 路径）
  - `FileUtils::setBackground`：记录原路径 `kind=image`
    （Wayland 直写、X11 daemon、`>= 100 MiB` transient 分支均记录）
  - `FileUtils::setDynamicWallpaper`：记录原路径 `kind=video`
  - 重复调用无妨（覆盖为最新手动设置）
- 不写入：`SetWallpaperTransient` / `SetDynamicWallpaperTransient`（轮播/临时切换）、
  锁屏/屏保
- 标记文件不在 custom-wallpapers 内，不参与 retention 与 100 MiB 复制规则

## 信号

### DynamicWallpaperChanged(path: String)

动态壁纸启用、更换或停用时发出。`path` 为空串表示已停用。
监听示例：

```bash
gdbus monitor --session --dest com.deepin.dde.desktop \
    --object-path /com/deepin/dde/desktop
```

## 注意事项

- 静态壁纸的缩放方式（壁纸显示方式）同样作用于视频帧；
  跨屏(BackgroundSpanned)模式下视频按单屏尺寸铺满，不做多屏画布拼接
- X11 与 Wayland（含 Treeland layer-shell）会话下均可使用
- 动态壁纸播放时静音、无限循环；面板被杀掉后 dbus 会按 .service 文件自动重新拉起
- 手动设置文件仍按保留策略管理：库内文件（含大文件）刷新 mtime 并受 retention 约束；
  库外 `< 100 MiB` 文件拷贝/复用入库；库外 `>= 100 MiB` 文件与所有 transient 接口只引用
  原文件，不承诺源文件移动/删除后仍生效
