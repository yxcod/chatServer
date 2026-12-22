# ChatServer

A C++17 instant-messaging server built with Drogon, MySQL Connector/C++, OpenSSL and Visual Studio 2022.

## Configuration

Set these environment variables before starting the server:

- `CHATSERVER_DB_HOST`
- `CHATSERVER_DB_USER`
- `CHATSERVER_DB_PASSWORD`
- `CHATSERVER_DB_SCHEMA`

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
