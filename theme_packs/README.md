# 全信主题资源包目录（theme_packs）

将此目录放在 `ChatServer.exe` 同级目录下（或通过环境变量 `BIGCHAT_THEME_PACK_DIR` 指定自定义路径）。

## 使用方式（免发版热上架）

1. 将每个新主题包文件夹（例如 `autumn_maple/`）直接复制到 `theme_packs/` 目录中；
2. 打开管理后台 →「星贝与商城」→「星贝商城」→ 点击 **「扫描主题包目录」**；
3. 点击对应主题包上的 **「一键导入并上架」**（或更新已有包时点 **「一键热更新推送」**）；
4. 客户端打开或刷新商城后，会在后台静默下载、SHA-256 校验并安装到本地缓存，无需弹窗、无需重新发版 App，也无需手动执行 SQL。

## 目录结构规范

```text
<pack_id>/                    # 仅限小写字母、数字、下划线、短横线
├── manifest.json             # 必填：套装名称、定价、配色与声明式特效配方 (fx)
├── wallpaper.webp            # 推荐：1134×2016 高清壁纸
├── icons/                    # 可选：自定义图标（chat.webp, friends.webp, profile.webp, shop.webp ...）
├── particles/                # 可选：自定义特效粒子贴图（透明 WebP/PNG）
└── ornaments/                # 可选：自定义挂件/头像框叠加图（frame.webp, charm.webp）
```
