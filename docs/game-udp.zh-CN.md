# 格斗游戏 UDP 中转（Windows 10）

复用 ChatServer.exe 和游戏 WebSocket，无需 Linux、TURN 或数据库变更。

1. 用 Visual Studio 重新生成 x64 Release，更新并重启 ChatServer.exe。原有 TCP 端口保持不变。
2. 管理员 PowerShell 放行游戏 UDP 端口。

   ```powershell
   New-NetFirewallRule -DisplayName "BigChat Game UDP" -Direction Inbound -Action Allow -Protocol UDP -LocalPort 5556
   ```

3. 如果公网 IP 在路由器上，将外部 UDP 5556 转发到服务器内网 IP 的 UDP 5556。如有云防火墙，同样放行。保持外部、内部端口一致。无需开放 MySQL。
4. 两台更新后的手机选「服务器中转」，进入格斗对战。首次支持 UDP 的游戏专线绑定时才启动监听。此时检查服务器端口。

   ```powershell
   Get-NetUDPEndpoint -LocalPort 5556 | Select-Object LocalAddress,LocalPort,OwningProcess
   ```

   确认所属进程为 ChatServer.exe。手机性能面板显示「UDP 中转」且持续收到游戏帧才表示链路生效。仅监听成功不能证明网络可达。测试后切回「智能推荐」。
5. 可选环境变量 CHATSERVER_GAME_UDP_PORT 可指定 1024 到 65535 的端口，设为 0 禁用。修改后重启进程并同步防火墙和端口映射。默认 5556，端口被占用时保持 WebSocket。

## 通信边界

- 登录用户在进行中的双人格斗房间绑定 stream 并声明 udpVersion=1 才协商端口。用一次性 grant 按房间派生独立标识和 HMAC 密钥。地址变化需重新验证。重绑、断开或被挤下线时撤销。
- 按键按序提前送达，缺号由原可靠链路补齐。战斗时钟、回滚、胜负仍由服务端处理。UDP 包最大 1200 字节。定期保留 WebSocket 校验帧，未收到 UDP 帧、超时或大包时继续发送可靠帧。
- UDP 提供消息认证和重放检查，不加密游戏帧。现有明文 WS 上的 grant 可被链路监听者读取，无法抵抗此类监听或主动篡改。公网生产环境应将聊天授权和游戏连接一起升级为 WSS。不要记录 grant 或密钥。
- 旧版继续使用原通信方式。旧版 TURN 环境变量不再读取，本次更新不会停止机器上独立安装的服务。

## 输入补发与统计

绑定响应提供 udpInputs=3 时，I 包按时间从早到晚携带 1～3 组连续的 (seq, at, keys)，每项为网络字节序 uint32。包长为 49、61 或 73 字节，沿用原认证方式。未声明能力时只发单组。每条输入仍走有序 WebSocket，UDP 仅提前应用下一个连续序号。下行计数器仅在 sendto 成功后递增，包含心跳回复和快照。
