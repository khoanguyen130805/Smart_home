#!/usr/bin/env python3
"""
Nhà Thông Minh - Member Management Server (Secure)
Chạy:
  pip install -r requirements.txt
  python server.py
API: http://localhost:5000
"""
import sqlite3
import json
import os
import secrets
import urllib.request
import threading
import time
from http.server import HTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlparse, parse_qs
from datetime import datetime, timedelta

import bcrypt
import jwt

DB_PATH = "members.db"
LOG_FILE = "login_security.log"
JWT_SECRET_FILE = ".jwt_secret"
JWT_ALGORITHM = "HS256"
JWT_EXPIRE_HOURS = 24

# Rate limiting
MAX_LOGIN_ATTEMPTS = 5
LOCKOUT_SECONDS = 300
ATTEMPT_WINDOW_SECONDS = 900

# ── Telegram ──
TG_TOKEN = os.environ.get("TG_TOKEN", "8671557529:AAG34hDllm1ZAci0PbEDzu-Ol3JBY4uQas8")
TG_CHATID = os.environ.get("TG_CHATID", "7689211086")

_rate_lock = threading.Lock()
_rate_by_ip = {}
_rate_by_user = {}


def get_jwt_secret():
    env = os.environ.get("JWT_SECRET")
    if env:
        return env
    if os.path.exists(JWT_SECRET_FILE):
        with open(JWT_SECRET_FILE, "r", encoding="utf-8") as f:
            secret = f.read().strip()
            if len(secret) >= 32:
                return secret
    secret = secrets.token_hex(32)
    with open(JWT_SECRET_FILE, "w", encoding="utf-8") as f:
        f.write(secret)
    print(f"[Security] JWT secret saved to {JWT_SECRET_FILE} (or set JWT_SECRET env)")
    return secret


JWT_SECRET = get_jwt_secret()


def send_telegram(msg):
    if not TG_TOKEN or TG_TOKEN == "YOUR_BOT_TOKEN":
        return
    try:
        url = f"https://api.telegram.org/bot{TG_TOKEN}/sendMessage"
        data = json.dumps({"chat_id": TG_CHATID, "text": msg, "parse_mode": "HTML"}).encode()
        req = urllib.request.Request(url, data=data, headers={"Content-Type": "application/json"})
        urllib.request.urlopen(req, timeout=5)
    except Exception as e:
        print(f"[Telegram] Lỗi: {e}")


def hash_password(plain: str) -> str:
    return bcrypt.hashpw(plain.encode("utf-8"), bcrypt.gensalt()).decode("utf-8")


def verify_password(plain: str, hashed: str) -> bool:
    if not plain or not hashed:
        return False
    try:
        return bcrypt.checkpw(plain.encode("utf-8"), hashed.encode("utf-8"))
    except ValueError:
        return False


def is_bcrypt_hash(value: str) -> bool:
    return value.startswith(("$2a$", "$2b$", "$2y$"))


def create_token(member: dict) -> str:
    payload = {
        "sub": member["id"],
        "username": member["username"],
        "role": member["role"],
        "ho_ten": member["ho_ten"],
        "exp": datetime.utcnow() + timedelta(hours=JWT_EXPIRE_HOURS),
        "iat": datetime.utcnow(),
    }
    return jwt.encode(payload, JWT_SECRET, algorithm=JWT_ALGORITHM)


def decode_token(token: str):
    try:
        return jwt.decode(token, JWT_SECRET, algorithms=[JWT_ALGORITHM])
    except jwt.ExpiredSignatureError:
        return None
    except jwt.InvalidTokenError:
        return None


def append_security_log(line: str):
    ts = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    entry = f"[{ts}] {line}\n"
    print(f"[Security] {line}")
    try:
        with open(LOG_FILE, "a", encoding="utf-8") as f:
            f.write(entry)
    except OSError as e:
        print(f"[Security] Cannot write log: {e}")


def init_db():
    con = sqlite3.connect(DB_PATH)
    cur = con.cursor()
    cur.execute("""
        CREATE TABLE IF NOT EXISTS members (
            id         TEXT PRIMARY KEY,
            username   TEXT UNIQUE NOT NULL,
            password   TEXT NOT NULL,
            role       TEXT NOT NULL DEFAULT 'guest',
            ho_ten     TEXT NOT NULL,
            phone      TEXT,
            room       TEXT,
            note       TEXT,
            created_at TEXT NOT NULL,
            builtin    INTEGER DEFAULT 0
        )
    """)
    cur.execute("""
        CREATE TABLE IF NOT EXISTS login_logs (
            id         INTEGER PRIMARY KEY AUTOINCREMENT,
            username   TEXT,
            ip         TEXT NOT NULL,
            user_agent TEXT,
            success    INTEGER NOT NULL,
            reason     TEXT,
            created_at TEXT NOT NULL
        )
    """)
    defaults = [
        ("builtin-1", "admin", "smarthome2025", "admin", "Quản Trị Viên", "", "", "Tài khoản hệ thống", "2025-01-01T00:00:00", 1),
        ("builtin-2", "ly", "nhathongminh", "admin", "Lý", "", "", "Admin phụ", "2025-01-01T00:00:00", 1),
        ("builtin-3", "guest", "guest123", "guest", "Khách vãng lai", "", "", "Tài khoản khách", "2025-01-01T00:00:00", 1),
    ]
    for d in defaults:
        cur.execute("INSERT OR IGNORE INTO members VALUES (?,?,?,?,?,?,?,?,?,?)", d)
    con.commit()
    con.close()
    migrate_plain_passwords()


def migrate_plain_passwords():
    con = sqlite3.connect(DB_PATH)
    cur = con.cursor()
    rows = cur.execute("SELECT id, username, password FROM members").fetchall()
    migrated = 0
    for mid, username, pw in rows:
        if pw and not is_bcrypt_hash(pw):
            cur.execute("UPDATE members SET password=? WHERE id=?", (hash_password(pw), mid))
            migrated += 1
            print(f"[Security] Password hashed: {username}")
    con.commit()
    con.close()
    if migrated:
        append_security_log(f"MIGRATION bcrypt {migrated} accounts")


def log_login_attempt(username, ip, user_agent, success, reason=""):
    con = sqlite3.connect(DB_PATH)
    cur = con.cursor()
    cur.execute(
        "INSERT INTO login_logs (username, ip, user_agent, success, reason, created_at) VALUES (?,?,?,?,?,?)",
        (username or "", ip, (user_agent or "")[:256], 1 if success else 0, reason, datetime.now().isoformat()),
    )
    con.commit()
    con.close()

    status = "OK" if success else "FAIL"
    append_security_log(f"{status} user={username or '?'} ip={ip} reason={reason or '-'}")

    if not success:
        check_login_anomaly(username, ip)


def check_login_anomaly(username, ip):
    con = sqlite3.connect(DB_PATH)
    cur = con.cursor()
    since = (datetime.now() - timedelta(minutes=15)).isoformat()

    fail_ip = cur.execute(
        "SELECT COUNT(*) FROM login_logs WHERE ip=? AND success=0 AND created_at>=?",
        (ip, since),
    ).fetchone()[0]

    fail_user = 0
    if username:
        fail_user = cur.execute(
            "SELECT COUNT(*) FROM login_logs WHERE username=? AND success=0 AND created_at>=?",
            (username, since),
        ).fetchone()[0]

    con.close()

    if fail_ip >= MAX_LOGIN_ATTEMPTS:
        send_telegram(
            f"🚨 <b>Cảnh báo bảo mật</b>\n"
            f"IP <code>{ip}</code> có {fail_ip} lần đăng nhập sai trong 15 phút."
        )
    elif username and fail_user >= MAX_LOGIN_ATTEMPTS:
        send_telegram(
            f"🚨 <b>Cảnh báo brute force</b>\n"
            f"Tài khoản <code>{username}</code>: {fail_user} lần sai / 15 phút\n"
            f"IP: <code>{ip}</code>"
        )


def _rate_bucket(store, key):
    now = time.time()
    bucket = store.get(key)
    if not bucket or now - bucket["window_start"] > ATTEMPT_WINDOW_SECONDS:
        bucket = {"attempts": 0, "window_start": now, "locked_until": 0}
        store[key] = bucket
    return bucket


def is_rate_limited(ip, username=None):
    now = time.time()
    with _rate_lock:
        ip_bucket = _rate_bucket(_rate_by_ip, ip)
        if ip_bucket["locked_until"] > now:
            return True, int(ip_bucket["locked_until"] - now), "ip"
        if username:
            user_bucket = _rate_bucket(_rate_by_user, username.lower())
            if user_bucket["locked_until"] > now:
                return True, int(user_bucket["locked_until"] - now), "user"
    return False, 0, ""


def record_failed_login(ip, username=None):
    now = time.time()
    with _rate_lock:
        for key, store in ((ip, _rate_by_ip), (username.lower() if username else None, _rate_by_user)):
            if not key:
                continue
            bucket = _rate_bucket(store, key)
            bucket["attempts"] += 1
            if bucket["attempts"] >= MAX_LOGIN_ATTEMPTS:
                bucket["locked_until"] = now + LOCKOUT_SECONDS
                append_security_log(f"LOCKOUT key={key} attempts={bucket['attempts']}")


def clear_rate_limit(ip, username=None):
    with _rate_lock:
        _rate_by_ip.pop(ip, None)
        if username:
            _rate_by_user.pop(username.lower(), None)


def get_member_by_username(username):
    con = sqlite3.connect(DB_PATH)
    con.row_factory = sqlite3.Row
    cur = con.cursor()
    row = cur.execute("SELECT * FROM members WHERE username=?", (username.strip().lower(),)).fetchone()
    con.close()
    return dict(row) if row else None


def member_public(row: dict) -> dict:
    d = dict(row)
    d.pop("password", None)
    return d


def get_members(filter_role=None, filter_room=None, search=None):
    con = sqlite3.connect(DB_PATH)
    con.row_factory = sqlite3.Row
    cur = con.cursor()
    q = "SELECT id, username, role, ho_ten, phone, room, note, created_at, builtin FROM members WHERE 1=1"
    params = []
    if filter_role:
        q += " AND role=?"
        params.append(filter_role)
    if filter_room:
        q += " AND room=?"
        params.append(filter_room)
    if search:
        q += " AND (ho_ten LIKE ? OR username LIKE ? OR phone LIKE ?)"
        params += [f"%{search}%"] * 3
    q += " ORDER BY builtin DESC, created_at DESC"
    rows = cur.execute(q, params).fetchall()
    con.close()
    return [dict(r) for r in rows]


def get_login_logs(limit=50):
    con = sqlite3.connect(DB_PATH)
    con.row_factory = sqlite3.Row
    cur = con.cursor()
    rows = cur.execute(
        "SELECT id, username, ip, user_agent, success, reason, created_at "
        "FROM login_logs ORDER BY id DESC LIMIT ?",
        (limit,),
    ).fetchall()
    con.close()
    return [dict(r) for r in rows]


def add_member(data):
    con = sqlite3.connect(DB_PATH)
    cur = con.cursor()
    try:
        cur.execute(
            "INSERT INTO members VALUES (?,?,?,?,?,?,?,?,?,?)",
            (
                f"mem-{int(datetime.now().timestamp() * 1000)}",
                data["username"].strip().lower(),
                hash_password(data["password"]),
                data.get("role", "guest"),
                data["ho_ten"].strip(),
                data.get("phone", ""),
                data.get("room", ""),
                data.get("note", ""),
                datetime.now().isoformat(),
                0,
            ),
        )
        con.commit()
        con.close()
        return True, "OK"
    except sqlite3.IntegrityError:
        con.close()
        return False, "Username đã tồn tại"


def update_member(mid, data):
    con = sqlite3.connect(DB_PATH)
    cur = con.cursor()
    fields, params = [], []
    for f in ["ho_ten", "phone", "room", "note", "role"]:
        if f in data:
            fields.append(f"{f}=?")
            params.append(data[f])
    if "password" in data and data["password"]:
        fields.append("password=?")
        params.append(hash_password(data["password"]))
    if not fields:
        con.close()
        return False, "Không có gì cập nhật"
    params.append(mid)
    cur.execute(f"UPDATE members SET {','.join(fields)} WHERE id=? AND builtin=0", params)
    ok = cur.rowcount > 0
    con.commit()
    con.close()
    return ok, "OK" if ok else "Không tìm thấy hoặc không thể sửa tài khoản hệ thống"


def delete_member(mid):
    con = sqlite3.connect(DB_PATH)
    cur = con.cursor()
    cur.execute("DELETE FROM members WHERE id=? AND builtin=0", (mid,))
    ok = cur.rowcount > 0
    con.commit()
    con.close()
    return ok


def authenticate(username, password, ip, user_agent):
    limited, retry_after, kind = is_rate_limited(ip, username)
    if limited:
        log_login_attempt(username, ip, user_agent, False, f"rate_limit_{kind}")
        return False, None, f"Quá nhiều lần thử. Thử lại sau {retry_after}s", 429, retry_after

    member = get_member_by_username(username)
    if not member or not verify_password(password, member["password"]):
        record_failed_login(ip, username)
        log_login_attempt(username, ip, user_agent, False, "invalid_credentials")
        return False, None, "Sai tên đăng nhập hoặc mật khẩu", 401, 0

    clear_rate_limit(ip, username)
    log_login_attempt(username, ip, user_agent, True, "login_ok")

    con = sqlite3.connect(DB_PATH)
    cur = con.cursor()
    prev = cur.execute(
        "SELECT ip FROM login_logs WHERE username=? AND success=1 AND ip!=? ORDER BY created_at DESC LIMIT 1",
        (username, ip),
    ).fetchone()
    con.close()
    if prev and prev[0] != ip:
        append_security_log(f"ANOMALY user={username} new_ip={ip} prev_ip={prev[0]}")
        send_telegram(
            f"⚠️ <b>Đăng nhập từ IP mới</b>\n"
            f"👤 <code>{username}</code>\n"
            f"🌐 IP mới: <code>{ip}</code>\n"
            f"🌐 IP cũ: <code>{prev[0]}</code>"
        )

    token = create_token(member)
    return True, token, "OK", 200, 0


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        print(f"[{datetime.now().strftime('%H:%M:%S')}] {fmt % args}")

    def client_ip(self):
        forwarded = self.headers.get("X-Forwarded-For", "")
        if forwarded:
            return forwarded.split(",")[0].strip()
        return self.client_address[0]

    def send_json(self, code, obj, extra_headers=None):
        body = json.dumps(obj, ensure_ascii=False).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET,POST,PUT,DELETE,OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type, Authorization")
        if extra_headers:
            for k, v in extra_headers.items():
                self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def get_bearer_user(self):
        auth = self.headers.get("Authorization", "")
        if not auth.startswith("Bearer "):
            return None
        return decode_token(auth[7:].strip())

    def require_admin(self):
        user = self.get_bearer_user()
        if not user:
            return None, 401, "Chưa đăng nhập hoặc token hết hạn"
        if user.get("role") != "admin":
            return None, 403, "Chỉ admin mới có quyền này"
        return user, None, None

    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET,POST,PUT,DELETE,OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type, Authorization")
        self.end_headers()

    def read_body(self):
        length = int(self.headers.get("Content-Length", 0))
        return json.loads(self.rfile.read(length)) if length else {}

    def _face_routes(self, method):
        # Chỉ xử lý các path thuộc face/smart — tránh đọc body của route khác
        FACE_PATHS = [
            "/api/face/status", "/api/face/register", "/api/face/capture",
            "/api/face/watch/start", "/api/face/watch/stop",
            "/api/face/recognize", "/api/smart/telegram"
        ]
        p = urlparse(self.path).path
        if p not in FACE_PATHS:
            return None   # ← không phải face route, bỏ qua NGAY, không đọc body

        try:
            import face_door as fd
        except ImportError:
            return self.send_json(503, {"ok": False, "msg": "Cài opencv-contrib-python: pip install -r requirements.txt"})

        if method == "GET" and p == "/api/face/status":
            return self.send_json(200, {"ok": True, **fd.get_status()})

        # recognize đọc raw multipart tự xử lý — KHÔNG gọi read_body()
        body = self.read_body() if (method != "GET" and p != "/api/face/recognize") else {}

        if method == "POST" and p == "/api/face/register":
            name = (body.get("name") or "").strip()
            samples = int(body.get("samples", 50))
            ok, msg, total = fd.register_user(name, samples)
            return self.send_json(200 if ok else 400, {"ok": ok, "msg": msg, "total": total})

        if method == "POST" and p == "/api/face/capture":
            name = (body.get("name") or "").strip()
            count = int(body.get("count", 5))
            ok, msg, total = fd.register_capture(name, count)
            if ok:
                fd.train_model()
            return self.send_json(200 if ok else 400, {"ok": ok, "msg": msg, "total": total})

        if method == "POST" and p == "/api/face/watch/start":
            esp = body.get("esp_ip") or os.environ.get("ESP_IP", "192.168.1.100")
            ok, msg = fd.start_watch(esp)
            return self.send_json(200 if ok else 400, {"ok": ok, "msg": msg})

        if method == "POST" and p == "/api/face/watch/stop":
            ok, msg = fd.stop_watch()
            return self.send_json(200, {"ok": ok, "msg": msg})

        if method == "POST" and p == "/api/smart/telegram":
            msg = body.get("message") or body.get("noi_dung") or ""
            if not msg:
                return self.send_json(400, {"ok": False, "msg": "Thiếu nội dung"})
            send_telegram(msg)
            return self.send_json(200, {"ok": True, "msg": "Đã gửi Telegram"})

        if method == "POST" and p == "/api/face/recognize":
            import numpy as np
            content_type   = self.headers.get("Content-Type", "")
            content_length = int(self.headers.get("Content-Length", 0))
            raw = self.rfile.read(content_length)

            # Parse multipart/form-data để lấy bytes ảnh
            img_bytes = None
            if "multipart" in content_type:
                # Lấy boundary sạch
                boundary = None
                for part in content_type.split(";"):
                    part = part.strip()
                    if part.startswith("boundary="):
                        boundary = part[9:].strip().encode()
                        break
                if boundary:
                    parts = raw.split(b"--" + boundary)
                    for seg in parts:
                        if b'name="image"' in seg or b"filename=" in seg:
                            if b"\r\n\r\n" in seg:
                                img_bytes = seg.split(b"\r\n\r\n", 1)[1]
                                # Xóa trailing \r\n--
                                img_bytes = img_bytes.rstrip(b"\r\n-")
                                break
            else:
                img_bytes = raw

            if not img_bytes or len(img_bytes) < 100:
                return self.send_json(400, {"matched": False, "msg": "Không có ảnh hoặc ảnh rỗng"})
            try:
                import cv2
                nparr = np.frombuffer(img_bytes, np.uint8)
                img   = cv2.imdecode(nparr, cv2.IMREAD_COLOR)
                if img is None:
                    return self.send_json(400, {"matched": False, "msg": "Không decode được ảnh"})
                gray     = cv2.cvtColor(img, cv2.COLOR_BGR2GRAY)
                face_roi = fd._detect_face(gray)
                if face_roi is None:
                    return self.send_json(200, {
                        "matched": False, "confidence": 100.0,
                        "name": None, "msg": "Không phát hiện khuôn mặt — nhìn thẳng camera"
                    })
                face_roi = cv2.resize(face_roi, (200, 200))
                if not fd.MODEL_FILE.exists():
                    return self.send_json(200, {
                        "matched": False, "confidence": 100.0,
                        "msg": "Chưa có model — vào face_register.html đăng ký trước"
                    })
                rec = fd._get_recognizer()
                rec.read(str(fd.MODEL_FILE))
                fd._load_labels()
                label_id, conf = rec.predict(face_roi)
                name    = fd._labels.get(label_id, "?")
                matched = conf < fd.MIN_CONFIDENCE
                esp_ip  = os.environ.get("ESP_IP", "192.168.1.234")
                if matched:
                    fd.open_main_door(esp_ip)
                return self.send_json(200, {
                    "matched":    matched,
                    "confidence": round(float(conf), 1),
                    "name":       name,
                    "msg": f"Chào {name}! Cửa đã mở ✅" if matched
                           else f"Không khớp — thử lại (conf={conf:.0f})"
                })
            except Exception as e:
                return self.send_json(500, {"matched": False, "msg": f"Lỗi server: {str(e)}"})

        return None

    def do_GET(self):
        p = urlparse(self.path)
        qs = parse_qs(p.query)

        face_resp = self._face_routes("GET")
        if face_resp is not None:
            return face_resp

        if p.path == "/api/auth/me":
            user = self.get_bearer_user()
            if not user:
                return self.send_json(401, {"ok": False, "msg": "Token không hợp lệ"})
            return self.send_json(
                200,
                {
                    "ok": True,
                    "data": {
                        "username": user["username"],
                        "role": user["role"],
                        "ho_ten": user["ho_ten"],
                    },
                },
            )

        if p.path == "/api/auth/logs":
            admin, code, msg = self.require_admin()
            if not admin:
                return self.send_json(code, {"ok": False, "msg": msg})
            limit = min(int(qs.get("limit", ["50"])[0]), 200)
            return self.send_json(200, {"ok": True, "data": get_login_logs(limit)})

        if p.path == "/api/members":
            admin, code, msg = self.require_admin()
            if not admin:
                return self.send_json(code, {"ok": False, "msg": msg})
            members = get_members(
                filter_role=qs.get("role", [""])[0] or None,
                filter_room=qs.get("room", [""])[0] or None,
                search=qs.get("search", [""])[0] or None,
            )
            return self.send_json(200, {"ok": True, "data": members})

        if p.path == "/api/stats":
            admin, code, msg = self.require_admin()
            if not admin:
                return self.send_json(code, {"ok": False, "msg": msg})
            all_m = get_members()
            today = datetime.now().strftime("%Y-%m-%d")
            return self.send_json(
                200,
                {
                    "ok": True,
                    "data": {
                        "total": len(all_m),
                        "admin": sum(1 for m in all_m if m["role"] == "admin"),
                        "guest": sum(1 for m in all_m if m["role"] == "guest"),
                        "today": sum(1 for m in all_m if m["created_at"].startswith(today)),
                    },
                },
            )

        # Serve file HTML trực tiếp — điện thoại có thể mở qua IP
        html_files = [
            "face_scan.html", "face_register.html", "login.html",
            "control_FIXED.html", "monitor_ai.html", "digital_twin_3d.html",
            "members.html", "hand_3d.html"
        ]
        req_path = p.path.lstrip("/") or "face_scan.html"
        if req_path in html_files and os.path.isfile(req_path):
            return self._serve_file(req_path)

        return self.send_json(404, {"ok": False, "msg": "Not found"})

    def _serve_file(self, filepath):
        import mimetypes
        if not os.path.isfile(filepath):
            return self.send_json(404, {"ok": False, "msg": f"Không tìm thấy: {filepath}"})
        mime, _ = mimetypes.guess_type(filepath)
        mime = mime or "text/plain"
        with open(filepath, "rb") as f:
            data = f.read()
        self.send_response(200)
        self.send_header("Content-Type", mime + ("; charset=utf-8" if "text" in mime else ""))
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        self.wfile.write(data)

    def do_POST(self):
        face_resp = self._face_routes("POST")
        if face_resp is not None:
            return face_resp

        if self.path == "/api/auth/login":
            data = self.read_body()
            username = (data.get("username") or "").strip().lower()
            password = data.get("password") or ""
            if not username or not password:
                return self.send_json(400, {"ok": False, "msg": "Thiếu username hoặc password"})

            ok, token, msg, code, retry = authenticate(
                username, password, self.client_ip(), self.headers.get("User-Agent", "")
            )
            if not ok:
                headers = {"Retry-After": str(retry)} if code == 429 else None
                return self.send_json(code, {"ok": False, "msg": msg, "retry_after": retry}, headers)

            member = get_member_by_username(username)
            return self.send_json(
                200,
                {
                    "ok": True,
                    "token": token,
                    "expires_in": JWT_EXPIRE_HOURS * 3600,
                    "user": member_public(member),
                },
            )

        if self.path == "/api/members":
            admin, code, msg = self.require_admin()
            if not admin:
                return self.send_json(code, {"ok": False, "msg": msg})
            data = self.read_body()
            if not data.get("username") or not data.get("password") or not data.get("ho_ten"):
                return self.send_json(400, {"ok": False, "msg": "Thiếu thông tin bắt buộc"})
            ok, msg = add_member(data)
            if ok:
                tg = (
                    f"🏠 <b>Nhà Thông Minh · Thành viên mới</b>\n\n"
                    f"👤 <b>Họ tên:</b> {data['ho_ten']}\n"
                    f"🔑 <b>Username:</b> {data['username']}\n"
                    f"🎭 <b>Vai trò:</b> {'👑 Admin' if data.get('role') == 'admin' else '🏠 Guest'}\n"
                    + (f"🚪 <b>Phòng:</b> {data['room']}\n" if data.get("room") else "")
                    + (f"📞 <b>SĐT:</b> {data['phone']}\n" if data.get("phone") else "")
                    + f"📅 <b>Ngày:</b> {datetime.now().strftime('%d/%m/%Y %H:%M')}"
                )
                send_telegram(tg)
                return self.send_json(201, {"ok": True, "msg": "Đã thêm thành viên"})
            return self.send_json(400, {"ok": False, "msg": msg})

        return self.send_json(404, {"ok": False, "msg": "Not found"})

    def do_PUT(self):
        if self.path.startswith("/api/members/"):
            admin, code, msg = self.require_admin()
            if not admin:
                return self.send_json(code, {"ok": False, "msg": msg})
            mid = self.path.split("/")[-1]
            ok, msg = update_member(mid, self.read_body())
            return self.send_json(200 if ok else 400, {"ok": ok, "msg": msg})
        return self.send_json(404, {"ok": False, "msg": "Not found"})

    def do_DELETE(self):
        if self.path.startswith("/api/members/"):
            admin, code, msg = self.require_admin()
            if not admin:
                return self.send_json(code, {"ok": False, "msg": msg})
            mid = self.path.split("/")[-1]
            ok = delete_member(mid)
            return self.send_json(
                200 if ok else 400,
                {"ok": ok, "msg": "Đã xóa" if ok else "Không tìm thấy hoặc không thể xóa tài khoản hệ thống"},
            )
        return self.send_json(404, {"ok": False, "msg": "Not found"})


if __name__ == "__main__":
    init_db()
    server = HTTPServer(("0.0.0.0", 5000), Handler)
    print("=" * 50)
    print("  Nhà Thông Minh · Member Server (Secure)")
    print("  http://localhost:5000")
    print("  bcrypt + JWT + rate limit + login log")
    print("  Ctrl+C để dừng")
    print("=" * 50)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nĐã dừng server.")
