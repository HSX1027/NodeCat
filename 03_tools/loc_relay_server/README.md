# CyberPet 校园好友位置共享轻量中继服务端（阿里云部署指南）

零第三方依赖，仅使用 Python 3 标准库（`http.server` / `json` / `threading` / `time`），适用于任意阿里云 ECS（Ubuntu / Debian / Alibaba Cloud Linux / CentOS）。

## 隐私与安全设计

- **不落盘历史轨迹**：坐标仅存于内存，超过 `600s`（10 分钟）未上报自动清除；`friends.json` 仅存好友关系与 `device_token` 的 SHA-256 哈希。
- **模糊位置在设备端完成**：设备开启 `LOC_PRIVACY_FUZZY` 时在 S3 本地叠加 `<=150m` 随机偏移后再上报，服务端拿不到精确坐标。
- **隐身立即下线**：`mode="offline"` 会立即擦除内存中的在线坐标。
- **严格好友隔离**：`/v1/loc/sync` 与 `/v1/loc/poke` 仅对**互为好友**设备生效；配对码 10 分钟有效、用过即废；`poke` 强制 30s 冷却防刷屏。
- **`GET /health` 零泄露**：仅返回服务运行时间与当前活跃设备计数，不暴露任何坐标或设备 ID。

---

## 1. 本地快速运行与自测

```bash
# 运行端到端自动化测试（验证配对、防冒充、精确/模糊/隐身同步、拍一拍冷却、删好友隔离）
python3 test_server.py

# 启动中继服务（默认监听 0.0.0.0:8765）
python3 server.py --host 0.0.0.0 --port 8765
```

测试健康检查：
```bash
curl -s http://127.0.0.1:8765/health
```

---

## 2. 阿里云 ECS 一键部署（systemd 常驻）

假设将本目录上传到服务器 `/opt/cyberpet-loc-relay/`：

```bash
sudo mkdir -p /opt/cyberpet-loc-relay
sudo cp server.py /opt/cyberpet-loc-relay/
sudo chmod +x /opt/cyberpet-loc-relay/server.py
```

创建 systemd 服务 `/etc/systemd/system/cyberpet-loc.service`：

```ini
[Unit]
Description=CyberPet Campus Location Relay Server
After=network.target

[Service]
Type=simple
User=nobody
Group=nogroup
WorkingDirectory=/opt/cyberpet-loc-relay
ExecStart=/usr/bin/python3 /opt/cyberpet-loc-relay/server.py --host 127.0.0.1 --port 8765 --data-file /var/lib/cyberpet-loc/friends.json
Restart=always
RestartSec=3
StandardOutput=journal
StandardError=journal

# 如直接裸跑 HTTP（不经 Nginx 反代），将 --host 改为 0.0.0.0
[Install]
WantedBy=multi-user.target
```

> 注意：若使用 `User=nobody`，请先创建数据目录并赋权：
> ```bash
> sudo mkdir -p /var/lib/cyberpet-loc
> sudo chown -R nobody:nogroup /var/lib/cyberpet-loc
> ```
> （若系统无 `nogroup`，可用 `nobody:nobody` 或新建专用用户 `useradd -r -s /sbin/nologin cyberpet`。）

启动并设置开机自启：
```bash
sudo systemctl daemon-reload
sudo systemctl enable --now cyberpet-loc
sudo systemctl status cyberpet-loc
```

---

## 3. 防火墙与阿里云安全组放行

1. **阿里云控制台安全组**：
   - 若直接 HTTP 测试：放行入方向 TCP **`8765`**（建议仅调试阶段开放）。
   - 若使用 Nginx HTTPS 反代（推荐生产）：放行入方向 TCP **`443`**（以及申请证书时的 **`80`**）。
2. **机内系统防火墙**：
   - Ubuntu / Debian (`ufw`):
     ```bash
     sudo ufw allow 443/tcp
     # 或裸 HTTP 调试端口：sudo ufw allow 8765/tcp
     ```
   - Alibaba Cloud Linux / CentOS (`firewalld`):
     ```bash
     sudo firewall-cmd --permanent --add-port=443/tcp
     sudo firewall-cmd --reload
     ```

---

## 4. 可选：Nginx HTTPS 反向代理（推荐）

由于 PICO 网关走 `esp_http_client` 支持标准 HTTPS，建议生产环境配域名 + Let's Encrypt HTTPS（`server.py` 继续监听 `127.0.0.1:8765`）：

```nginx
server {
    listen 443 ssl http2;
    server_name loc.your-domain.com;

    ssl_certificate     /etc/letsencrypt/live/loc.your-domain.com/fullchain.pem;
    ssl_certificate_key /etc/letsencrypt/live/loc.your-domain.com/privkey.pem;

    # 不在 Nginx 访问日志里记录请求体
    access_log off;

    location / {
        proxy_pass http://127.0.0.1:8765;
        proxy_http_version 1.1;
        proxy_set_header Host $host;
        proxy_set_header X-Real-IP $remote_addr;
        proxy_read_timeout 15s;
    }
}
```

重载 Nginx：
```bash
sudo nginx -t && sudo systemctl reload nginx
```

之后在 S3 固件 `loc_share_config_t.server_url` 填入 `https://loc.your-domain.com`（或调试期 `http://<ECS_IP>:8765`）即可。

---

## 5. HTTP API 速查

| 接口 | 方法 | 说明 |
|---|---|---|
| `/health` | `GET` | 健康检查（不返回坐标与用户信息） |
| `/v1/loc/pair/create` | `POST` | 申请 10 分钟有效 6 位配对码 |
| `/v1/loc/pair/bind` | `POST` | 输入对方 6 位码建立双向好友 |
| `/v1/loc/sync` | `POST` | 上传自身状态并拉取互为好友点位与 `poke` |
| `/v1/loc/friend/remove` | `POST` | 解除好友关系并清理待投递 `poke` |
| `/v1/loc/poke` | `POST` | 向好友发“拍一拍”（30s 冷却限频） |
