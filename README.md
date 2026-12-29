# ChatServer

[全信 AI 接手、维护与发布手册](docs/AI_HANDOFF.md) · 包含客户端、官网、管理中心、服务端、测试和回滚步骤。

A C++17 instant-messaging server built with Drogon, MySQL Connector/C++, OpenSSL and Visual Studio 2022.

## Configuration

The connection pool uses local MySQL at `127.0.0.1` (default port) and schema `chatbase`. Public IP changes do not require a database host change. Verify local TCP access and MySQL account permissions before starting the server.

Without a topology the existing single-machine defaults are unchanged. See [单机与分角色部署](docs/node-roles.zh-CN.md) for the optional shared topology, Caddy routing, private link keys, and explicit MySQL credentials for media nodes.

The JWT signing secret is currently fixed in `UserLoginService.cpp`, so
`CHATSERVER_JWT_SECRET` is not required. Move it back to secure external
configuration before deploying the project publicly.

Optional database pool settings:

- `CHATSERVER_DB_POOL_SIZE` (default: `10`)
- `CHATSERVER_DB_ACQUIRE_TIMEOUT_SECONDS` (default: `10`)

See `.env.example` for local development placeholders. Never commit real credentials.

Tencent Cloud voice transcription reads `config/tencent_asr.local.json` from
the process working directory or beside `ChatServer.exe`. Copy
`config/tencent_asr.example.json`, fill in `appId`, `secretId`, `secretKey`,
and keep the local file out of Git. Run `sql/voice_transcription.sql` once
before using `/api/audio/transcribe`. Chat voice transcription uses Tencent
Cloud `SentenceRecognition` (Cloud API 3.0), which accepts audio up to 60
seconds and a Base64-encoded request body up to 3 MB.

## Build

Open `ChatServer.sln` with Visual Studio 2022 and build the x64 configuration. The project currently expects Boost 1.86 at `C:\boost_1_86_0`.

By default, the HTTP/WebSocket service listens on port `5555`.

# Logging and crash reports

ChatServer writes rotating runtime logs to `logs/` next to `ChatServer.exe`.
Each runtime log is limited to 20 MB and the latest 10 files are retained.

Unhandled Windows exceptions, fatal signals, and uncaught C++ exceptions create
files in `logs/crashes/`:

- `crash-<time>-p<process>-t<thread>.log`: exception details and stack trace.
- `crash-<time>-p<process>-t<thread>.dmp`: Windows minidump for Visual Studio or WinDbg.

Keep the matching `.pdb` file beside the deployed executable. When reporting a
crash, first provide the crash `.log` and the latest `chat-server` runtime log.
If the text stack is incomplete, also provide the matching `.dmp`, `.pdb`, and
the Git commit ID.

## 多人合作游戏

新项目沿用[多人合作游戏联网架构决策](docs/multiplayer-host.zh-CN.md)，由玩家手机承担实时战斗计算，按需中转。

## Game history

Run [sql/game_history.sql](sql/game_history.sql) on the application's MySQL
schema **before** deploying the server. Account deletion also uses this table.
No new environment variables are required.

`POST /api/games/history/sync` uses the active bearer session. The JSON body
contains `userName` (must match the session), `game` (arena, gomoku or xiangqi),
`records` (upserts) and `removed` (match IDs). Send empty arrays to restore.
Each array accepts at most 200 items. Successful responses have `code` 100,
`game` and the newest 200 `records` for this player and game. Match IDs are
unique within that scope. Each record contains `id`, `at` (Unix milliseconds),
`mode`, `outcome`, `opponent`, `mine`, `rival`, `score` and `detail`.
The endpoint backs up personal match summaries reported by the app. No chat,
avatars or game inputs are needed. These summaries are unsuitable for ranking.

## 全信管理中心

[第一阶段启用指南](admin/README.md) 包含 MySQL 迁移、Windows 管理员配置、HTTPS 站点和验证步骤。未配置 BIGCHAT_ADMIN_CONFIG 时管理入口和统计任务默认关闭。

## 图片预览部署

普通图片和群相册接口在 `thumb=1` 时接受可选的 `side`。头像用 128，网格用 320，聊天用 448，空间封面用 960。缺省和未知尺寸沿用 448，未指定 `thumb=1` 时返回原件。图片较小或解码器不支持时可能回传原件。诊断可读取响应头 `X-Image-Preview`（尺寸或 `source`）、`X-Preview-Queue-Ms` 和 `X-Preview-Work-Ms`。

Windows x64 Release 更新后沿用原工作目录，无数据库变更。服务账号需要能在工作目录下读写 `.bigchat-previews-v2`。该目录仅供进程内部使用，部署时应排除在静态文件发布范围之外。普通预览按需占用 16384 个固定槽位，每个最多 128 KiB，合计最多 2 GiB 文件内容，另有文件系统开销。槽位复用时校验完整资源标识、尺寸和原图版本。正常运行时无需清理。停服维护时可清除其中的 `.bcp` 缓存，保留隐私保护用的空 `.private` 标记文件。

普通上传会尝试在空闲队列预生成常用尺寸，队列繁忙和历史图由访问时按需生成。隐私图片和隐私视频封面跳过预生成、内存及磁盘缩略图缓存。客户端仍须在上传和下载时携带 `privacy=1`。

普通图片下载和群相册缩略图支持单段字节续传。首次响应返回 `Accept-Ranges: bytes` 和 `ETag`。连接中断时，使用原 URL、`Range: bytes=N-` 和原响应的 `If-Range` 版本值请求余下数据。仅当返回 206 且版本、范围和长度一致时才可拼接。版本变化或不支持的范围会回退到完整响应。隐私媒体不启用此功能。无需迁移数据库或清理缓存。
