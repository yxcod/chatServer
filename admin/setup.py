"""Create a local single-owner configuration outside both web roots."""
import base64
import getpass
import hashlib
import json
import os
import re
import secrets
import sys
from pathlib import Path

if len(sys.argv) != 2 or not Path(sys.argv[1]).is_absolute():
    sys.exit("请传入站点和仓库之外的配置文件绝对路径")
path = Path(sys.argv[1])
if path.exists():
    sys.exit("文件已存在，请选择新路径")
origin = input("管理站点 HTTPS 地址（不含路径） ").strip().rstrip("/")
name = input("管理员名称 ").strip()
if not re.fullmatch(r"https://[a-z0-9.-]+(:[0-9]{1,5})?", origin) or not re.fullmatch(r"[A-Za-z0-9_.-]{3,40}", name):
    sys.exit("地址或管理员名称无效")
pwd = getpass.getpass("管理密码（至少 14 位） ")
if not 14 <= len(pwd) <= 120 or pwd != getpass.getpass("再次输入 "):
    sys.exit("密码长度不符或不一致")
salt = secrets.token_hex(16)
key = secrets.token_hex(16)
config = dict(origin=origin, name=name, salt=salt, key=key,
              hash=hashlib.pbkdf2_hmac("sha256",pwd.encode(),salt.encode(),600000).hex())
with os.fdopen(os.open(path,os.O_CREAT|os.O_EXCL|os.O_WRONLY,0o600),"w") as f:
    json.dump(config,f)
print("请在验证器中手动添加 TOTP，SHA1，6 位，30 秒。密钥只显示本次，请勿分享")
print(base64.b32encode(key.encode()).decode().rstrip("="))
