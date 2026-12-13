# 全信格斗联机部署指南

适用环境为 Windows Server 上的 ChatServer（Visual Studio 2022、x64、默认端口 5555），另配一台有固定公网 IPv4 的 Ubuntu 24.04 LTS 主机运行 coturn。两台手机都需更新。局域网、IPv6/IPv4 直连、重连和原有服务器中转不依赖 coturn。仅升级 ChatServer 不会开启 TURN。

## 1. 准备与分工

| 位置 | 要做的事 | 公网入站端口 |
| --- | --- | --- |
| Windows | 编译 ChatServer，用同机 Caddy 终止 HTTPS/WSS | TCP 80、443 |
| Ubuntu | 安装 coturn，转发双方游戏输入 | UDP 3478、TCP 3478、UDP 49160–49259 |
| DNS | 将 api.example.com 指向 Windows，turn.example.com 指向 Ubuntu | 两条 A 记录，直连解析，关闭 CDN 代理 |

全文域名请换成自己的。TURN 主机可直接用固定公网 IPv4。API 端要使用手机信任的 HTTPS/WSS 证书，本方案需一个域名。无需给 TURN 单独买证书，本配置仅启用 TURN/UDP 与 TURN/TCP，没有启用 TURNS。游戏的 WebRTC 数据通道使用 DTLS。TCP 3478 是手机连接 TURN 的备选传输，仍需放通 UDP 中继端口。选择离两位玩家都近、线路好的节点，注意带宽计费。100 个中继端口仅供初期测试，多个传输和重试会占用额外分配。

Windows 只有一台时，可在支持虚拟化的主机用 [Hyper-V](https://learn.microsoft.com/windows-server/virtualization/hyper-v/get-started/install-hyper-v) 创建 Ubuntu 虚拟机并分配独立公网地址。先确认云商支持嵌套虚拟化及额外地址，避免在远程生产机直接改虚拟交换机。只有一个端口映射型公网 IP 时优先用独立 Linux 主机。本指南不要求在 Windows 上装 Docker 或 WSL。

## 2. 在 Ubuntu 配置 coturn

以下按一台**全新专用主机**编写。已有 coturn 的主机应先备份、合并配置，保留已有用户和密钥。两台服务器都要校时，临时凭据按 Unix 时间过期。

先在云安全组和系统防火墙放行上表 Linux 端口。保留现有 SSH 管理通道。使用 UFW 时执行以下命令，未启用 UFW 的主机不要在远程会话中盲目启用。

```bash
sudo apt update
sudo apt install -y coturn openssl
sudo systemctl stop coturn
sudo ufw allow 3478/udp
sudo ufw allow 3478/tcp
sudo ufw allow 49160:49259/udp
sudo ufw status
ip -4 -br addr
timedatectl status
```

运行 `sudo -i` 进入 root shell。请先改下面三个变量。若公网 IP 直接出现在网卡上，LOCAL 与 PUBLIC 填同一个地址。若公网地址由云平台一对一映射，LOCAL 写网卡实际地址，PUBLIC 写映射后的公网地址。此时云平台必须支持同端口映射和公网回环，双方都使用同一台 TURN 时尤其重要。

```bash
TURN_NAME=turn.example.com
LOCAL=203.0.113.10
PUBLIC=203.0.113.10
umask 077
test -s /etc/bigchat-turn.key || openssl rand -hex 32 > /etc/bigchat-turn.key
chmod 600 /etc/bigchat-turn.key
cp -a /etc/turnserver.conf "/etc/turnserver.conf.backup.$(date +%s)"
install -m 640 -o root -g turnserver /dev/null /etc/turnserver.conf
cat > /etc/turnserver.conf <<CONF
listening-port=3478
listening-ip=$LOCAL
relay-ip=$LOCAL
min-port=49160
max-port=49259
realm=$TURN_NAME
fingerprint
use-auth-secret
static-auth-secret=$(cat /etc/bigchat-turn.key)
no-cli
no-tls
no-dtls
no-tcp-relay
no-multicast-peers
total-quota=80
user-quota=8
denied-peer-ip=0.0.0.0-255.255.255.255
allowed-peer-ip=$PUBLIC
denied-peer-ip=::-ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff
CONF
if [ "$LOCAL" != "$PUBLIC" ]; then
  echo "external-ip=$PUBLIC/$LOCAL" >> /etc/turnserver.conf
fi
systemctl enable coturn
systemctl restart coturn
systemctl is-active coturn
ss -lntup | grep ':3478'
exit
```

这里将允许的 TURN 对端限制到本机公网地址，与客户端双方只交换本节点 relay 候选的设计配套。不要用于其他需要单侧中继或多节点的业务。不要开启匿名访问。不要把 5555、远程桌面、SSH 或数据库加入中继端口范围。若启动失败，在服务器本地查看 `sudo journalctl -u coturn -n 50 --no-pager`，不要发送原始日志或配置文件。不要把真实密钥上传到第三方测试网页。

## 3. 在 Windows Server 部署 WSS

如果已有正常的 HTTPS 反向代理和证书，复用它。确保 /api/chat 和 /api/game 都能升级 WebSocket，转发 Authorization 和查询参数，代理在同机经 127.0.0.1 访问 ChatServer 并覆盖 X-Forwarded-Proto 为 https。后端只信任本机代理的这个标志或原生 TLS。两个通道都要满足条件。

下面按全新 Caddy 安装演示。先在云安全组确认 TCP 80/443，确认端口没有被 IIS 等服务占用，域名 A 记录已生效，没有错误的 AAAA 记录。从 [Caddy 官方下载页](https://caddyserver.com/download) 下载 Windows amd64 的 caddy.exe，放到 C:\BigChatProxy，限制该目录仅管理员和服务账户可写。用管理员 PowerShell 执行，先替换域名。

```powershell
Set-Location C:\BigChatProxy
Resolve-DnsName api.example.com
Resolve-DnsName turn.example.com
Test-NetConnection 127.0.0.1 -Port 5555
Get-NetTCPConnection -State Listen -LocalPort 80,443 -ErrorAction SilentlyContinue
New-NetFirewallRule -DisplayName 'BigChat HTTPS' -Direction Inbound -Action Allow -Protocol TCP -LocalPort 80,443
@'
api.example.com {
    reverse_proxy 127.0.0.1:5555 {
        header_up X-Forwarded-Proto https
    }
}
'@ | Set-Content -Encoding ascii .\Caddyfile
.\caddy.exe validate --config C:\BigChatProxy\Caddyfile --adapter caddyfile
.\caddy.exe run --config C:\BigChatProxy\Caddyfile --adapter caddyfile
```

验证启动后另开 PowerShell，运行 `curl.exe -I https://api.example.com/`，不能加 -k。没有根路由时 404 也能证明 TLS 握手成功，502 则检查 5555。正式使用时先按 Ctrl+C 停止前台 Caddy，再注册服务，避免重复占用端口。服务账户的证书目录可能与登录账户不同，启动后再验证一遍 HTTPS。

```powershell
sc.exe create BigChatProxy start= auto binPath= "C:\BigChatProxy\caddy.exe run --config C:\BigChatProxy\Caddyfile --adapter caddyfile"
sc.exe start BigChatProxy
Get-Service BigChatProxy
w32tm /query /status
```

等所有客户端完成 HTTPS/WSS 迁移，确认登录、聊天、文件和游戏可用后，再在安全组限制公网直连 5555。保留本机 Caddy 访问，提前关闭会影响旧客户端。

## 4. Windows 编译与临时凭据

在后端仓库确认工作区并拉取 main，使用 VS 2022 打开 ChatServer.sln，选 Release / x64，重新生成。保留原有数据库和运行目录配置。先在测试端口或维护窗口替换程序，重启会中断现有连接。

通过管理员的安全文件传输渠道把 Ubuntu 的 /etc/bigchat-turn.key 那一行 64 位十六进制值保管到 Windows 的受限密钥存储。此密钥保持两端一致，不能提交、发到聊天、写入 App 或作为命令行参数。以下适合从 PowerShell 启动 ChatServer，切换到实际运行目录后执行，输入不会回显。

```powershell
$env:CHATSERVER_TURN_HOST = 'turn.example.com'
$secret = Read-Host 'TURN shared secret' -AsSecureString
try {
    $env:CHATSERVER_TURN_SECRET = [System.Net.NetworkCredential]::new('', $secret).Password.Trim()
    if ($env:CHATSERVER_TURN_SECRET -cnotmatch '^[A-Fa-f0-9]{64}$') { throw 'Invalid TURN secret format' }
    Start-Process -FilePath .\ChatServer.exe -WorkingDirectory (Get-Location).Path
} finally {
    Remove-Item Env:CHATSERVER_TURN_SECRET -ErrorAction SilentlyContinue
    $secret.Dispose()
}
```

环境变量只传给本次启动的子进程。若用 Windows 服务或其他守护工具运行，应在其受限服务环境中注入同名变量并重启。VS 内直接 F5 不会继承另一个 PowerShell 中的环境。HOST 只填主机名或 IPv4，不含协议和端口。凭据有效期 900 秒，签发仅限正在对战的玩家。无需改 MySQL。

## 5. 手机构建配置与验证

DNS 和代理可用后，重新构建两端 Release 时追加以下 Flutter 参数。域名不带末尾斜杠，替换成自己的实际域名。直接按原默认 IP 编译仍能使用原通道，无法获得 TURN 凭据。

```text
--dart-define=APP_ENV=production
--dart-define=API_BASE_URL=https://api.example.com
--dart-define=WS_BASE_URL=wss://api.example.com
--dart-define=GAME_STUN_URL=stun:turn.example.com:3478,stun:stun.cloudflare.com:3478,stun:stun.l.google.com:19302
```

1. 两端登录并进入同一格斗对局，确认性能面板显示游戏专线正在收帧。
2. 两端都手动选“TURN 中转”，应显示 TURN 中转且有往返时间。检查双方能移动、出招和同步血量。只有 TCP 3478 端口测试成功不足以验证 TURN。
3. 同一 Wi-Fi 选智能推荐，确认仍优先局域网。切回一台 5G、一台 Wi-Fi，重新开局，观察公网直连、TURN 或服务器中转的实际结果。手动“公网 P2P”仅测试直连，失败时保留游戏服务器中转。
4. 提示未配置时核对两端版本、API/WS 域名、代理头、后端进程环境与系统时间。分配失败时检查 3478、密钥与时钟。拿到候选仍超时，检查 49160–49259/UDP、云端端口映射与回环。网络运营商可能阻断某些路径，不保证 TURN 比已有服务器中转更快。
5. 回退时两端先选服务器中转，取消后端进程的 TURN 环境变量并重启。保留 HTTPS/WSS。专用节点不用时关闭 coturn 与对应公网规则。密钥泄露时同时轮换两端密钥并重启。

参考 [coturn 配置](https://github.com/coturn/coturn/blob/master/examples/etc/turnserver.conf)、[临时凭据算法](https://github.com/coturn/coturn/blob/master/README.turnserver)、[访问控制](https://manpages.debian.org/bookworm/coturn/turnserver.1.en.html)、[Caddy 自动 HTTPS](https://caddyserver.com/docs/automatic-https)、[Windows 服务](https://caddyserver.com/docs/running#windows-service) 和 [WebSocket 反向代理](https://caddyserver.com/docs/caddyfile/directives/reverse_proxy)。
