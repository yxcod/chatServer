# 全信 BigChat 项目维护与迭代交接手册

更新于 2026-12-29。适用于从零接手的 AI、客户端开发者、Windows 服务维护者和发布人员。两个仓库内的 `docs/AI_HANDOFF.md` 在本次交付时内容一致，可以单独阅读。本文路径按所属仓库根目录计算。

## 1. 接手前五分钟

全信是一套即时通信应用。Flutter 客户端通过 HTTP 获取历史和传输媒体，通过 WebSocket 接收实时事件。C++ 服务负责会话、权限、业务数据和游戏。Vue 管理中心走独立管理接口。官网和安装包由 Web 服务器独立提供。先确定问题落在哪一条链路，避免只改一个页面就发布。

| 工作目录与远程仓库 | 本次文档提交之前的代码基线 | 内容 |
| --- | --- | --- |
| [flutter_base · BigChat](https://github.com/yxcod/BigChat) | [5332b39](https://github.com/yxcod/BigChat/commit/5332b3962dc0ac05192773e80483daa2d080769a) | Flutter、Android、iOS、游戏资源、官网、安卓增量构建和 Windows 发布工具 |
| [chatServer · chatServer](https://github.com/yxcod/chatServer) | [d984a48](https://github.com/yxcod/chatServer/commit/d984a48a76fc1a651df7da0524592f57f6f245a8) | C++ 服务、SQL、Vue 后台、节点示例和测试 |

两个仓库都使用 `main`。原 Mac 的 `/Users/mac/code` 是父目录，两个子目录各自提交。**上述提交是可追溯的源码快照。** 线上 EXE、数据库结构、Caddy 配置、官网静态文件和用户手里的安装包可能分别来自不同日期。开始排障时单独记录各自版本。

### 新电脑首次检出

以下命令只在空工作目录执行。需要已有的 GitHub 访问权限。不要在已有项目上重复克隆。

~~~sh
git clone https://github.com/yxcod/BigChat.git flutter_base
git clone https://github.com/yxcod/chatServer.git chatServer
~~~

已有工作区先执行以下只读检查，再决定是否需要同步。同步前使用 `git fetch origin`、`git log --left-right --oneline HEAD...origin/main`。无本地改动且确认目标分支后才快进更新。

~~~sh
git -C flutter_base status -sb
git -C flutter_base log -3 --oneline
git -C chatServer status -sb
git -C chatServer log -3 --oneline
~~~

1. 先读当前环境适用的 `AGENTS.md`。在原工作区，按父级约定加载对应项目记忆，再看 `全信-AI共享开发记忆.md` 末尾和相关子仓库的 `AGENTS.md`。只读咨询无需登记。开发前登记任务编号、范围与文件，完成或暂停时追加同编号结果。共享记录无法访问时说明情况并给出可合并条目。
2. 看工作区差异和正在进行的任务。保留其他协作者的修改。不要清空工作区、强推、覆盖本地配置或整目录替换服务。
3. 问题先写成可复现步骤，记录平台、账号类型、网络、客户端构建号、服务版本、实际与预期。用测试账号与隔离数据，日志先脱敏。当前代码、运行配置和实测结果优先于旧文档。
4. 定好验收与回退方式。代码提交、构建、真机覆盖安装、后端换包、数据库迁移、发布官网和应用商店是不同操作。按用户授权范围执行。

## 2. 按问题找入口

| 症状或需求 | 客户端从这里读 | 服务端或外部检查 |
| --- | --- | --- |
| 冷启动、首屏闪烁、皮肤不一致 | `lib/main.dart`、`lib/app/widgets/app_launch_splash.dart`、`lib/app/theme/`、`lib/features/star_shop/` | 主题包版本、本地缓存与 `ThemePackStore.h` |
| 登录、断线、被挤下线、重复通知 | `lib/utils/http.dart`、`WebSocketManager.dart`、`gloabl.dart`、`storageUtil.dart` 均在 utils 下 | `UserLoginService.cpp`、`ChatManageController.cpp`、`HeartbeatManager.cpp`、`AccessPolicy.h` |
| 私聊、群聊、历史分页、撤回、未读 | `lib/pages/chatDialog.dart`、`lib/pages/groupPages/groupChatDialog.dart`、`lib/features/chat/` | `ChatService.cpp`、`ChatDao.cpp`、`GroupMessageDao.cpp`、`GroupMsgReadDao.cpp` |
| 文件发送、取消、重试、二次播放 | `lib/features/chat/application/chat_attachment_upload.dart`、`lib/core/network/large_transfer.dart`、`lib/core/media/` | `FilesController.cpp`、`MediaStorage.cpp`、`MediaAccessDao.cpp`、`ImageThumbnail.cpp` |
| 群资源、云盘、计划 | `lib/features/group_resources/`、`drive/`、`plans/` 均在 features 下 | `GroupResourceController.cpp`、`DriveService.cpp`、`PlanService.cpp`，配套 SQL |
| 隐私、拉黑、举报和安全模式 | `lib/features/privacy/`、`blacklist/`、`reporting/`、`account/application/safety_mode.dart` | 权限策略、管理接口、`admin/src/Safety.vue`、`sql/admin_safety.sql` |
| 星贝、星铺、装扮、聊天特效 | `lib/features/points/`、`star_shop/`、`chat_effects/` | `PointsService.cpp`、`admin/src/Points.vue`、`StarShopAdmin.vue`、`sql/points.md` |
| 游戏联机和重连 | `lib/features/games/`、`assets/games/` | `GameRoomService.cpp`、`GameUdpService.cpp`、`docs/multiplayer-host.zh-CN.md`、`docs/game-udp.zh-CN.md` |
| 官网、客户端更新或安装失败 | `tool/official_site/site/`、`lib/features/updates/`、`tool/android_release/` | Caddy、公开版本清单、安装包、增量补丁和签名 |
| 运营后台报错 | `chatServer/admin/src/App.vue`、`api.ts` 与对应页面 | `AdminService.cpp`、管理配置、本地 5556 及管理反代 |

其他功能按 `lib/features/` 下业务名定位，如 `friends`、`groups`、`moments`、`user_space`、`location`、`nearby`、`calls`、`lan`、`documents`、`notices`、`settings`。路由从 `lib/routes/routeIndex.dart` 追。查不到页面时先搜索界面文字和请求路径，注意 `gloabl.dart` 是仓库现有拼写。

## 3. 可复现的本地开发环境

### Flutter 和移动端

从 `flutter_base` 运行。交接 Mac 使用 Flutter `3.52.0-0.2.pre`，修订 `6d6e752110`。优先比对 `pubspec.yaml` 的 SDK 约束、`pubspec.lock`、本地依赖 `third_party/office_viewer` 和 iOS 的 `Podfile.lock`。首次接手先用原版本验证，不顺手升级整个依赖树。

~~~sh
flutter --version
flutter doctor -v
flutter pub get
flutter devices
dart analyze lib test
flutter test --no-pub
~~~

Android 需要 Android SDK、匹配 Gradle 的 JDK 和设备。iOS 需要 Mac、Xcode、CocoaPods、签名团队与设备授权。先确认 `lib/core/config/app_config.dart` 中 `AppConfig.validate` 的限制。默认环境为 production。**dev 包名只隔离安装与本地数据，仍需显式指定测试服务。** 以下示例中的保留域名须替换为获授权的测试地址。

~~~sh
flutter run --flavor dev --dart-define=API_BASE_URL=https://test.example.invalid --dart-define=WS_BASE_URL=wss://test.example.invalid
~~~

检查请求、媒体和 WebSocket 实际去向。生产使用 HTTPS/WSS。不要把供应商服务端密钥放入 Dart、资源或编译参数。地图、极光推送、Agora 通话、语音转写等还依赖外部服务，缺失时单独记录未验证的功能。

### Windows 服务和管理中心

1. 按 `chatServer/README.md`、`ChatServer.sln` 和 `ChatServer.vcxproj` 核对 VS 2022、C++17、Release x64、Windows SDK、Drogon、Boost、OpenSSL、MySQL Connector/C++ 的头文件、库和运行时 DLL。确认本机依赖目录及实际输出目录。不要假设另一台电脑有相同盘符。
2. 准备隔离 MySQL 8 和匹配版本的数据结构。默认单机连接本地 `chatbase`。先检查建表条件与增量脚本，再以测试凭据运行。不要直接连接正式库做联调。
3. 在 VS 的开发者命令行从服务仓库根目录编译，保存匹配的 EXE 和 PDB。使用独立测试工作目录、媒体卷与配置。启动后检查日志和 `/hello`，再测一个需要登录的接口。

~~~powershell
msbuild .\ChatServer.sln /m /t:Rebuild /p:Configuration=Release /p:Platform=x64
~~~

4. 管理中心是 Vue 3、TypeScript 和 Vite。在 `chatServer/admin` 安装兼容的 Node.js、npm 和 Chrome 后运行下列命令。开发时用 `npm run dev`。测试占用本机 5188，使用模拟响应，仍需单独验证真实管理接口。正式部署只更新构建后的静态资源，保留原有鉴权及反代。

~~~sh
npm ci
npm run build
npm test
~~~
## 4. 改动时沿着数据流检查

### 启动、界面与原生桥接

`lib/main.dart` 先做配置校验、存储初始化和启动装扮读取，再由 `AppLaunchGate` 协调首屏及异步初始化。改启动图或动效时覆盖首次安装、已有缓存、无网、主题切换、退出重登和低内存恢复。不要让可延后执行的网络任务阻塞首帧。

统一使用 `lib/shared/widgets/app_modal.dart`。短确认用 `showAppDialog`，长说明用 `showAppSheet` 配合 `AppGuide`，菜单用 `showAppMenu`。主操作排最后，危险操作标注 `destructive: true`，保留返回值和关闭限制。适配窄屏、大字号、深色、键盘和安全区。WebView 游戏复用 `assets/games/shared/app-modal.css`，修改同步到导出模板。

原生调用从 Dart 的 MethodChannel 名称反查 `android/app/src/main/kotlin/com/example/flutter_base/MainActivity.kt` 和 `ios/Runner/AppDelegate.swift`。Android 更新还要读同目录 `AndroidUpdate.kt`。源代码目录名与正式包名不同，改权限要同时检查平台清单、运行时申请与拒绝后的降级。

### 聊天、同步与权限

- 沿页面 → `lib/features/chat/application/chat_store.dart` → `lib/api/`、`HttpUtil` 和 `WebSocketManager` 跟踪。实时事件、历史和本地快照可能乱序到达。以同一消息的本地标识和服务端标识核对合并、排序、去重、回执与未读。
- `lib/features/chat/domain/` 内的 `chat_message_mapper.dart`、`chat_realtime_event.dart`、`history_pager.dart` 负责字段转换、事件和历史分页。`data/` 下的 `chat_local_cache.dart`、`conversation_snapshot_store.dart`、`hidden_messages_store.dart`、`hidden_conversations_store.dart` 涉及重启恢复。测试删除后重新拉取、跨账号和多次重连。区分本地隐藏、服务端撤回与清除历史。
- 服务入口看 `ChatServer.cpp`、`Logger.cpp` 的初始化与路由，再找控制器、Service、DAO、Model。鉴权与业务权限都在服务端检查。包含好友关系、双向拉黑、群成员、禁言、资源访问和会话有效性。只隐藏按钮无法保护数据。
- 新增消息字段时，先让后端兼容缺省值和老请求，覆盖持久化、历史 JSON 和实时事件，然后补 Dart 解析、缓存兼容、私聊与群聊渲染。验证旧端接收新消息、新端读取旧记录、断网重连以及发送失败重试。

### 文件取消、断点续传和视频缓存

1. 从聊天页的待发送消息找到上传任务，继续追到 `chat_attachment_upload.dart`、`large_transfer.dart` 和服务端 `/api/transfer`。普通附件及视频从 8 MiB 起走分片，单片最多 960 KiB，单文件最多 4 GiB。小文件与隐私消息走原有路径，隐私附件及视频上限 300 MiB。图片、语音和局域网直传另查对应实现。
2. 取消、发送中删除、退出账号都要检查队列、在途请求、重试定时器、服务端暂存及消息状态。验证取消后字节不再增长，重连不再续发，迟到的成功回调不会让消息重新出现。完成与取消相撞时根据服务端结果核对，避免重复发消息。
3. 断线恢复先获取服务端已收偏移。逐片追加、最终摘要和确认都要覆盖重复请求。网关透传认证、二进制请求体、`X-File-SHA256`，为最终合并与校验预留时间。下载检查 Range、If-Range、ETag、Content-Range、206 和 416，禁用对私有资源的共享缓存。
4. 视频查看 `lib/shared/widgets/app_video_player.dart`、`lib/core/media/video_segments.dart`、`video_thumbnail_cache.dart`。缩略图、已缓冲片段和完整本地文件要分别判断。复现时首播、拖动、退出、再打开，记录缓存命中及实际网络字节。未完整播放不能假设整段已落盘。检查账号隔离、隐私清理、磁盘不足和损坏恢复。图片另看 `lib/core/cache/`。
5. 服务器扩盘先读 `MEDIA_STORAGE.md`、`LARGE_TRANSFER.md`、`DRIVE.md`。核对 `config/media-volumes.json`、盘符、服务账户权限、容量预警与保留空间。备份要保留文件时间和隐藏的校验文件。不要把上传、暂存或预览目录挂到公网。

### 其他跨端功能

- 游戏从 `lib/features/games/game_session.dart`、`game_transport.dart`、`game_runtime.dart`、`game_room.dart`、`game_udp_channel.dart` 追到房间服务。客户端展示和服务端裁决分别验证。覆盖观战、断线、房主退出、超时和重复结算。修改 `games/` 下的源工程后检查 `assets/games/` 内实际发布的资源。
- 积分、商品、资源归属涉及写操作。核对交易幂等、余额和流水的事务一致性、失败回滚及管理审计。改商品后验证旧客户端、下载失败和主题回退。
- 后台从 `admin/src/api.ts` 的 action 找到 `AdminService.cpp` 对应分支。检查权限、二次验证、审计与敏感字段显示时长。安全模式测试覆盖计时、手动确认和异常退出。管理界面仅展示必要数据。

## 5. 网络、双栈和官网排障

客户端策略以 `lib/core/config/app_config.dart`、`lib/core/network/direct_routes.dart` 和 `app_connection_monitor.dart` 为准。下表按本次源码整理。域名、证书、DNS 和实时可达性在部署时另行核验。

| 入口 | 用途 |
| --- | --- |
| `https://app.quanxinapp.com`，`wss://app.quanxinapp.com` | 常规业务和实时连接的回退入口，查隧道及其回源 |
| `api.quanxinapp.com:38471` | 直连业务、上传、`/api/chat` 与 `/api/game` 的 WebSocket |
| `img.quanxinapp.com:38471` | 图片下载 `/api/image/download` |
| `media.quanxinapp.com:38471` | 视频、语音、普通文件下载 |
| `https://www.quanxinapp.com` | 官网、`/version`、`/download`、`/android/` 和补丁 |

- 在「设置 → 网络线路」重新检测。`/hello` 快速探测期望 200 与 `Hello Drogon`，当前探测窗口约 1.5 秒。显示直连只说明当时可达。上传、下载、图片和官网需要各自测量。切 Wi-Fi、热点与蜂窝后留意旧连接和 VPN。禁止自动重放无法判定成功与否的写请求。
- 比较同一设备、同一文件、同一时段，记录 A/AAAA、IPv4/IPv6、最终 URL、TLS、首字节时间、持续速度和服务器出口。100 Mbps 理论约 12.5 MB/s，30 Mbps 上行理论约 3.75 MB/s。发文件受发送端上行影响。用户下载还受服务端上行影响。
- 官网源码在 `tool/official_site/site/`。先比对线上 `index.html`、`main.js`、`main.css` 和图标，再查 `tool/official_site/BigChatDownload.caddy` 与实际加载配置。检查下载按钮、二维码、重定向、单连接与分段下载、服务端 Range 响应及合成摘要。仅 IPv4 的用户必须有可达路径。不要把历史直连地址写成唯一下载入口。
- DNS 的 `_acme-challenge` CNAME 用于证书验证委托，和业务 A/AAAA、代理开关、下载线路分开排查。保留续期链路与验证域名的控制权，令牌只授所需区域权限。不要按旧截图复填服务器 IP 或改全域代理。

获得测试授权后可用以下命令检查公开资源。将占位构建号替换成当前清单中的实际值。若服务未正确支持 Range，限制下载量。

~~~sh
curl -fsS https://www.quanxinapp.com/version
curl -4 -IL https://www.quanxinapp.com/download
curl -6 -IL https://www.quanxinapp.com/download
curl -L -D - -o /dev/null --max-filesize 1048576 -r 0-1023 'https://www.quanxinapp.com/android/<versionCode>.apk'
~~~

期望最后一条返回 206 和正确的字节区间。HEAD 与 GET 可能经过不同处理，必要时以实际 GET 为准。本机没有 IPv6 时记录环境限制。
## 6. 服务端维护与部署

### 代码与数据库规则

- 新表必须有覆盖全部持久化字段的 `*Model`，类型与 MySQL 对齐。DAO 映射模型，Service 校验业务输入并序列化，控制器处理请求与鉴权。新增 C++ 文件同时登记 `ChatServer.vcxproj` 和 `ChatServer.vcxproj.filters`。
- Windows 头文件可能定义 min/max 宏，调用写成 `(std::min)(a, b)`、`(std::numeric_limits<T>::max)()`。暂存新增文件后在服务仓库执行 `sh tests/windows_minmax.sh`，人工检查跨行及头文件。不要靠本机编译开关掩盖问题。
- `sql/` 包含分期脚本。先看 `SHOW CREATE TABLE`、索引、字符集和现有迁移记录，按功能计算差异。登录检查 `single_active_session.sql`，管理检查 `admin_phase1.sql`、`admin_safety.sql`，群资源检查 `group_resource.sql` 与视频封面增量，云盘和计划看 `drive.sql`、`plan.sql`。星贝、星铺按说明和对应 `_check.sql` 验证。不要批量重放全部 SQL 或将 `userTest.sql` 导入正式库。
- 数据变更前做可恢复备份并在副本演练。优先加兼容列、部署支持两种结构的服务、回填、核验、最后移除旧字段。记录脚本顺序与行数，考虑 DDL 隐式提交。降级 EXE 不会自动回退数据库。

### 目前一台主机运行全部功能

若当前已正常运行，且只升级到本次角色拆分版本，保持 `CHATSERVER_TOPOLOGY` 与 `CHATSERVER_NODE` 都未设置，无需新增角色配置、SQL、Caddy 规则或客户端升级。对于更早版本，仍需核对中间各次迁移。显式套用 `deploy/nodes.json` 会改为回环监听。

1. 维护前记录现有进程、启动方式、工作目录、版本、监听端口、配置位置及可用空间。备份 EXE、PDB、依赖、配置、数据库与媒体，确认恢复路径。等待在途传输与对局结束。
2. 在 Windows 重新生成 Release x64，停止旧服务，确认端口释放。保留配置、DLL、日志、数据和原工作目录，按依赖差异替换程序。用原服务账户和启动方式恢复，避免并发启动两个写相同目录的实例。
3. 默认应用监听 `0.0.0.0:5555`，限制防火墙入口，公网由 Caddy 提供 TLS。管理接口依赖 `BIGCHAT_ADMIN_CONFIG`，仅监听本机 5556，检查 `/api/admin/v1` 和 `admin/README.md`。管理凭据及安全模式签名材料须独立保管。不要把管理端口暴露到公网。
4. 验收本机 `http://127.0.0.1:5555/hello`、外部探活、登录、两端互发、历史、上传下载、游戏和已启用的管理功能。检查日志、异常退出、磁盘与连接池。失败时停止新进程，恢复兼容的旧程序和配置，复测。保留故障日志和匹配 PDB。
5. 容量分析从 `docs/single-node.zh-CN.md`、`SingleNode.h` 与连接池设置开始。分开测长连接数、活跃发信数、媒体吞吐和峰值延迟。同步采集 CPU、内存、磁盘延迟、数据库等待和上行带宽。单元测试中的模拟数量不能换算成真实在线人数。

### 以后增加不同 IP 的服务器

先通读 [节点部署说明](https://github.com/yxcod/chatServer/blob/main/docs/node-roles.zh-CN.md)。同一套二进制按拓扑选择职责。每个角色只指向一个节点，可以合并角色。当前没有自动故障转移或任意多副本的会话同步。

| 角色 | 负责内容 | 拆分检查 |
| --- | --- | --- |
| core | 登录、聊天、在线状态、客户端 WebSocket、管理、计划、游戏授权和结算 | 会话归属、管理隔离、与游戏及媒体节点的内部调用 |
| media | 音视频、图片、附件、分片、云盘、群资源和转写 | MySQL、卷映射、共享权限、向 core 校验、临时文件 |
| game | 房间和对局状态、模拟、倒计时、推送 | 内存状态、重启丢局风险、专网连通和 UDP 部署约束 |

- 两机主服务加媒体参考 `deploy/nodes.media.json`，三机参考 `deploy/nodes.split.json`。所有节点使用同版本程序和相同拓扑，`CHATSERVER_TOPOLOGY` 指向本机配置文件，`CHATSERVER_NODE` 选择对应节点。密钥、服务账户和访问权限按节点配置。改后重启。
- 用加密专网的私有 IPv4 互联并保留源地址。内部 HTTP/WS 的认证不能替代传输加密。按节点说明设置链路密钥、防火墙、MySQL 8 与加密 SMB 共享，核对 `mediaMounts`。禁止公开数据库、共享、管理和 `/_bigchat/*` 路径。
- 运行 `.\ChatServer.exe --check-nodes` 检查拓扑并生成路由片段。另测真实连接、凭据、磁盘读写和链路中断。备份 Caddy，仅更新业务反代部分，同时检查直连与隧道回源，保留官网、证书、管理隔离和请求头。先 `caddy validate` 再加载。
- 验收跨节点登录、文件权限、群资源、游戏重连及节点故障。若回退，先停止分离的写入进程并核对新增数据，再恢复原拓扑、数据路径和反代。拆分机器后仍需单独解决公网出口带宽。

## 7. 安装、更新与回退

### Android 正式版与增量包

先读 `flutter_base/tool/android_release/README.md`、`安卓增量发布维护.md` 和 `windows/部署说明.md`。正式包 `com.yxcod.bigchat`，测试包 `com.yxcod.bigchat.dev`，历史包 `com.example.flutter_base`。不同包名各有数据。遇到签名冲突不要卸载解决。

交接时已有的本地发版基准为 `1.1.6 (2012)`。此后源码仍可能继续更新。先比对线上 `/version`、本地发布历史、实际 APK 和目标提交，核对签名、包名、ABI、构建号及 SHA-256。不要复用已发布编号，尤其要注意 ARM64 构建号偏移。

~~~sh
flutter test --no-pub test/android_release_test.dart
dart analyze lib/features/updates test/android_release_test.dart
python3 tool/android_release/versions.py '替换成已核实的实际更新说明'
~~~

1. 最后一条是正式打包步骤，仅在有发布需求、签名环境和正确基线时运行。`versions.py` 调用 `build.sh` 与 `package.py`。检查生成的完整 APK、`release.json`、补丁基线、大小、摘要及重建结果。用户要增量包时明确交付「增量上传」目录或其压缩包，并保留完整包兜底。
2. 有增量目录时把其中 `Publish.ps1`、`release.json`、整个 `patches` 复制至 Windows 的 `C:\BigChatServer\BigChatIncoming\<实际版本号>`，避免多套一层。无增量目录则按部署说明传完整内容。上传区不能对公网开放。通过可信渠道核对脚本来源。
3. 在目标版本目录运行下方预览，检查补丁基线、重建文件、发布目标和空间。先备份原发布目录与版本清单。正式发布获授权后才去掉 `-Preview` 执行。不要同时清理仍被旧客户端依赖的版本。

~~~powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Publish.ps1 -Preview
~~~

4. 验收 `/version` 首项、`/download`、版本 APK、补丁下载、Range、SHA-256 和签名。用旧版「我的 → 其它 → 检查更新」验证增量、无匹配时全量、断网恢复和覆盖后登录记录。故障时恢复旧清单与匹配文件。已升级设备通常不能直接降级，必要时用更高版本号发布修复。
5. 官网界面更新另读 `tool/official_site/部署说明.md`。先备份站点目录和配置，对比待部署静态资源。发布 APK 不代表网页脚本也已同步，网页变化也无需重新签署 APK。

### iPhone 覆盖测试

在 `ios/Runner.xcworkspace` 确认团队、Bundle ID、签名和设备信任。以下是在 `flutter_base` 已完成依赖准备、明确指定测试设备后的示例。按实际版本替换尖括号。真机安装、TestFlight 和商店上架分别验收。

~~~sh
xcrun devicectl list devices
flutter build ios --release --no-pub --build-name='<版本名>' --build-number='<构建号>'
xcrun devicectl device install app --device '<设备ID>' build/ios/iphoneos/Runner.app
xcrun devicectl device process launch --device '<设备ID>' --terminate-existing com.yxcod.bigchat
~~~

覆盖前确认包标识和授权，保留用户数据。测试冷启动、推送、相册、话筒、后台切回、Wi-Fi 与蜂窝切换。记录设备实际显示的版本，不能只凭构建成功判断已安装。
## 8. 验证清单与已知限制

先做改动相关的最小回归，再跑全套，失败时保留首次输出。下面的命令分别从对应仓库根目录运行。

~~~sh
# flutter_base
flutter test --no-pub test/core/network/direct_routes_test.dart test/core/app_config_test.dart
flutter test --no-pub test/features/chat test/pages/chat_attachment_upload_test.dart
flutter test --no-pub test/core/large_transfer_test.dart test/core/received_video_cache_test.dart
flutter test --no-pub test/app/widgets/app_launch_splash_test.dart test/features/star_shop
flutter test --no-pub test/shared/widgets/app_modal_test.dart
flutter test --no-pub
dart analyze lib test
~~~

~~~sh
# chatServer
sh tests/node_plan.sh
sh tests/single_node.sh
sh tests/access_policy.sh
sh tests/windows_minmax.sh
# 涉及文件传输或媒体卷时按脚本准备编译依赖
sh tests/large_transfer.sh
sh tests/media_storage.sh
~~~

`tests/node_links.sh` 依赖已安装的 Drogon 和 Trantor，设置 `DROGON_PREFIX` 后验证回环节点。`tests/admin_dao.sh` 等数据库测试须先读脚本并准备独立临时库及 `TEST_MYSQL_SOCKET`、`JDBC_PREFIX` 等依赖，禁止指向生产。C++ 变更还应在 Windows 真实重建。运行脚本前检查临时目录、数据库操作和清理范围。

| 变更 | 必做的人工或联调检查 |
| --- | --- |
| 消息协议 | 两个账号，私聊与群聊，实时与历史一致，重连、重复投递、已读、撤回、拉黑、退出群 |
| 文件与媒体 | 8 MiB 前后、300 MiB 边界、超限、上传中取消或删除、恢复、两次播放、拖动、低空间、切换账号 |
| 网络与更新 | 仅 IPv4、双栈、蜂窝、热点、断网后恢复，分别测上传、播放、官网下载和应用内更新 |
| 后台与数据 | 无权限请求、二次确认、重复操作、审计、旧库升级、回滚，管理入口与公网隔离 |
| 多机 | 权限校验、共享可读性、单点中断、恢复顺序，确保只有一个进程拥有相应角色 |

**本次快照检查。** Flutter 727 项测试通过。`dart analyze lib test` 无错误，有 2 条未使用导入警告（`groupChatDialog.dart`）和 209 条提示。服务端节点规划、单机、访问策略和 Windows min/max 检查通过。管理后台类型检查与 Vite 构建通过。Playwright 并行时 `admin/tests/reports.spec.ts` 的新举报提醒有一次等待超时，`npm test -- --workers=1` 对应的串行复测 15 项通过。后续若复现，检查模拟时钟、状态轮询和列表请求完成顺序。本次没有执行 Windows EXE 构建、真实 MySQL 迁移、生产部署或新一轮真机验收。这里的数字只描述本次快照。

## 9. 安全、备份与交付

- Git 用于恢复已跟踪源码和文档。完整恢复还需独立加密备份数据库、媒体卷、服务工作目录、部署配置、Caddy 与证书续期配置、签名材料、发布清单和历史包。按版本关联，定期在隔离环境验证恢复。不要在 Git 提交、工单、截图或聊天中粘贴秘密。
- 历史代码的 `DatabaseConnectionPool.cpp` 和 `UserLoginService.cpp` 有固定凭据或签名配置的遗留风险。限制仓库访问，核查是否仍在使用，安排外置、轮换并评估旧会话失效。仅从最新版删除不能消除历史暴露。不要为排障打印内容。
- Mac 上的 `~/BigChatKeys`、签名助手和钥匙串需要单独迁移。Windows 管理配置旁的 `safety-signing.pem` 与 App 内置公钥配对。不得打进静态网站或随意重新生成。iOS 证书、推送、地图、语音服务和 DNS 令牌按最小权限管理。
- 完成任务时在两个仓库分别执行 `git status -sb`、`git diff --check`。只暂存本次范围，检查 `git diff --cached --stat` 和 `git diff --cached --check`。后端变更按仓库约定连同工程文件和测试提交并推到 origin，供另一台 Windows 电脑拉取。核对 `git rev-parse HEAD` 和 `git ls-remote origin refs/heads/main`，分支不同则按实际分支检查。若远程已前进，抓取并检查提交是否被包含，不强推。
- 改架构、配置、发版或恢复步骤时同步维护两个仓库里的手册，标注日期和对应代码基线，避免双份内容漂移。交接时明确哪些只在本地，哪些已推送、构建、安装、发布与验证。

### 下一次任务的交接模板

~~~text
任务编号与日期
用户目标与验收条件
基线、复现步骤和影响范围
变更文件、接口字段、兼容策略
新增配置名、SQL 顺序、是否重启或更新客户端
测试命令、环境、结果、失败项和未验证项
两个仓库各自的分支、提交号和远端核验结果
安装包或补丁路径、构建号、摘要、部署状态
备份位置、回退触发条件、恢复步骤、下一步
~~~

给新 AI 的第一条指令可以直接写成「先读这份手册和当前仓库规则，核对两仓分支、工作区和最近提交。针对我的任务列出受影响链路和验收条件，在授权范围内修改并测试。保留其他人的改动，最后分开汇报源码、构建和部署状态。」
