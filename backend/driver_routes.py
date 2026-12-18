import math
import os
import re
import secrets
from datetime import datetime, timedelta, timezone
from functools import wraps

from flask import Blueprint, Response, g, jsonify, request
from itsdangerous import BadSignature, SignatureExpired, URLSafeTimedSerializer
from werkzeug.security import check_password_hash, generate_password_hash

try:
    from otp_routes import _init_firebase_v1, _read_live_otp_cache
except ImportError:
    from backend.otp_routes import _init_firebase_v1, _read_live_otp_cache


ACCESS_TOKEN_TTL_SEC = 24 * 3600
REFRESH_TOKEN_TTL_SEC = 30 * 24 * 3600
LOGIN_MAX_ATTEMPTS = 5
LOGIN_LOCKOUT_MINUTES = 10
RESET_CODE_TTL_MINUTES = 10
MIN_PASSWORD_LEN = 8
CODE_REQUEST_COOLDOWN_SEC = 30
LIVE_STALE_AFTER_SEC = 120
ROUTE_DEFAULT_LIMIT = 500
ROUTE_MAX_LIMIT = 3000
DROWSY_EVENTS_LIMIT = 60
SNAPSHOT_MATCH_WINDOW_SEC = 120.0

_LOGIN_FAILS = {}
_CODE_REQUEST_LAST = {}
_SAFE_FILENAME_RE = re.compile(r"^[A-Za-z0-9_.\-]+\.jpg$")
_SAFE_DEVICE_RE = re.compile(r"^[A-Za-z0-9_\-]{1,80}$")


def _normalize_phone_variants(raw_phone):
    digits = re.sub(r"[^0-9]", "", str(raw_phone or ""))
    if not digits:
        return []
    variants = {digits}
    if digits.startswith("84") and len(digits) >= 10:
        variants.add("0" + digits[2:])
    elif digits.startswith("0") and len(digits) >= 9:
        variants.add("84" + digits[1:])
    return list(variants)


def _ensure_driver_tables(cur):
    cur.execute(
        """
        CREATE TABLE IF NOT EXISTS driver_contact_devices (
            driver_id INTEGER PRIMARY KEY REFERENCES driver_profiles(id) ON DELETE CASCADE,
            phone TEXT,
            fcm_token TEXT,
            updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
        )
        """
    )
    cur.execute(
        """
        CREATE TABLE IF NOT EXISTS trip_stops (
            id SERIAL PRIMARY KEY,
            trip_id INTEGER NOT NULL REFERENCES trips(id) ON DELETE CASCADE,
            stop_order INTEGER NOT NULL DEFAULT 1,
            stop_type TEXT NOT NULL DEFAULT 'DELIVERY',
            name TEXT NOT NULL,
            latitude DOUBLE PRECISION,
            longitude DOUBLE PRECISION,
            status TEXT NOT NULL DEFAULT 'PENDING',
            notes TEXT,
            created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
        )
        """
    )
    cur.execute(
        """
        CREATE TABLE IF NOT EXISTS driver_password_resets (
            id SERIAL PRIMARY KEY,
            user_id INTEGER NOT NULL,
            code_hash TEXT NOT NULL,
            expires_at TIMESTAMPTZ NOT NULL,
            used BOOLEAN NOT NULL DEFAULT FALSE,
            created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
        )
        """
    )
    cur.execute(
        """
        CREATE TABLE IF NOT EXISTS driver_hidden_alerts (
            access_log_id INTEGER NOT NULL,
            driver_id INTEGER NOT NULL,
            hidden_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
            PRIMARY KEY (access_log_id, driver_id)
        )
        """
    )


def _password_error(new_password, confirm_password):
    if new_password != confirm_password:
        return "Hai lần nhập mật khẩu mới không khớp."
    if len(new_password) < MIN_PASSWORD_LEN:
        return f"Mật khẩu mới cần tối thiểu {MIN_PASSWORD_LEN} ký tự."
    if new_password.isdigit() or new_password.isalpha():
        return "Mật khẩu mới cần có cả chữ và số."
    return None


def _bearing_deg(lat1, lon1, lat2, lon2):
    p1 = math.radians(lat1)
    p2 = math.radians(lat2)
    d_lon = math.radians(lon2 - lon1)
    y = math.sin(d_lon) * math.cos(p2)
    x = math.cos(p1) * math.sin(p2) - math.sin(p1) * math.cos(p2) * math.cos(d_lon)
    return (math.degrees(math.atan2(y, x)) + 360.0) % 360.0


def _parse_iso(value):
    if not value:
        return None
    try:
        dt = datetime.fromisoformat(str(value).replace("Z", "+00:00"))
    except ValueError:
        return None
    if dt.tzinfo is None:
        dt = dt.replace(tzinfo=timezone.utc)
    return dt


def _best_snapshot(snapshots, event_time):
    best = None
    best_diff = SNAPSHOT_MATCH_WINDOW_SEC
    if event_time is None:
        return None
    if event_time.tzinfo is None:
        event_time = event_time.replace(tzinfo=timezone.utc)
    for s in snapshots:
        if not isinstance(s, dict) or s.get("kind") != "DROWSINESS_ALERT" or s.get("deleted"):
            continue
        s_dt = _parse_iso(s.get("captured_at"))
        if s_dt is None:
            continue
        diff = abs((event_time - s_dt).total_seconds())
        if diff < best_diff:
            best_diff = diff
            best = s
    return best


def _check_rate_limit(key):
    entry = _LOGIN_FAILS.get(key)
    if not entry:
        return False, 0
    locked_until = entry.get("locked_until")
    now = datetime.now(timezone.utc)
    if locked_until and locked_until > now:
        remaining = int((locked_until - now).total_seconds())
        return True, max(1, remaining)
    if locked_until and locked_until <= now:
        _LOGIN_FAILS.pop(key, None)
    return False, 0


def _record_login_fail(key):
    entry = _LOGIN_FAILS.get(key) or {"count": 0, "locked_until": None}
    entry["count"] = int(entry.get("count", 0)) + 1
    if entry["count"] >= LOGIN_MAX_ATTEMPTS:
        entry["locked_until"] = datetime.now(timezone.utc) + timedelta(minutes=LOGIN_LOCKOUT_MINUTES)
    _LOGIN_FAILS[key] = entry
    return entry["count"]


def _clear_login_fails(key):
    _LOGIN_FAILS.pop(key, None)


def _find_driver_by_identifier(cur, identifier):
    ident = str(identifier or "").strip()
    if not ident:
        return None
    phone_variants = _normalize_phone_variants(ident)
    cur.execute(
        """
        SELECT
            u.id AS user_id,
            u.full_name,
            u.email,
            u.password_hash,
            u.role,
            u.status AS user_status,
            dp.id AS driver_id,
            dp.driver_code,
            dcd.phone,
            dcd.fcm_token
        FROM users u
        JOIN driver_profiles dp ON dp.user_id = u.id
        LEFT JOIN driver_contact_devices dcd ON dcd.driver_id = dp.id
        WHERE LOWER(u.email) = LOWER(%s)
           OR UPPER(dp.driver_code) = UPPER(%s)
           OR (%s AND REGEXP_REPLACE(COALESCE(dcd.phone, ''), '[^0-9]', '', 'g') = ANY(%s))
        LIMIT 1
        """,
        (ident, ident, bool(phone_variants), phone_variants or [""]),
    )
    return cur.fetchone()


def _send_reset_fcm(fcm_token, reset_code, purpose="đặt lại"):
    token = str(fcm_token or "").strip()
    if not token:
        return False
    app_instance = _init_firebase_v1()
    if app_instance is None:
        return False
    try:
        from firebase_admin import messaging

        msg = messaging.Message(
            token=token,
            notification=messaging.Notification(
                title=f"SmartFleet - Xác nhận {purpose} mật khẩu",
                body=f"Mã xác nhận {purpose} mật khẩu là {reset_code} (hiệu lực {RESET_CODE_TTL_MINUTES} phút).",
            ),
            data={
                "type": "PASSWORD_RESET",
                "code": str(reset_code),
                "expires_in_sec": str(RESET_CODE_TTL_MINUTES * 60),
            },
            android=messaging.AndroidConfig(priority="high"),
        )
        messaging.send(msg, app=app_instance)
        return True
    except Exception as e:
        print("[DRIVER RESET FCM ERROR]", repr(e))
        return False


def create_driver_blueprint(get_db_connection, secret_key, camera_history_dir=None, read_json_safe=None):
    bp = Blueprint("smartfleet_driver", __name__)
    serializer = URLSafeTimedSerializer(secret_key)

    def issue_driver_tokens(driver_id, user_id, driver_code):
        payload = {
            "driver_id": int(driver_id),
            "user_id": int(user_id),
            "driver_code": str(driver_code),
        }
        access_token = serializer.dumps({**payload, "type": "driver_access"}, salt="smartfleet-driver-access")
        refresh_token = serializer.dumps({**payload, "type": "driver_refresh"}, salt="smartfleet-driver-refresh")
        return access_token, refresh_token

    def driver_api_required(fn):
        @wraps(fn)
        def wrapped(*args, **kwargs):
            auth_header = str(request.headers.get("Authorization", "")).strip()
            if not auth_header.startswith("Bearer "):
                return jsonify(status="error", reason="AUTH_TOKEN_REQUIRED"), 401
            token = auth_header[7:].strip()
            if not token:
                return jsonify(status="error", reason="AUTH_TOKEN_REQUIRED"), 401
            try:
                payload = serializer.loads(token, salt="smartfleet-driver-access", max_age=ACCESS_TOKEN_TTL_SEC)
            except SignatureExpired:
                return jsonify(status="error", reason="TOKEN_EXPIRED"), 401
            except BadSignature:
                return jsonify(status="error", reason="INVALID_TOKEN"), 401

            if not isinstance(payload, dict) or payload.get("type") != "driver_access":
                return jsonify(status="error", reason="INVALID_TOKEN_TYPE"), 401

            g.driver = payload
            return fn(*args, **kwargs)

        return wrapped

    def _driver_payload(row):
        return {
            "driver_id": row["driver_id"],
            "user_id": row["user_id"],
            "driver_code": row["driver_code"],
            "full_name": row["full_name"],
            "email": row["email"],
            "phone": row["phone"] or "",
        }

    # ========================================================
    # 1. DRIVER AUTH (LOGIN, FIREBASE PHONE, REFRESH, FORGOT, RESET)
    # ========================================================

    @bp.post("/api/driver/auth/login")
    def driver_login():
        data = request.get_json(silent=True) or {}
        identifier = str(data.get("identifier") or data.get("email") or "").strip()
        password = str(data.get("password", ""))
        if not identifier or not password:
            return jsonify(status="error", reason="MISSING_FIELDS", message="Vui lòng nhập tài khoản và mật khẩu."), 400

        rate_key = identifier.lower()
        locked, retry_sec = _check_rate_limit(rate_key)
        if locked:
            return jsonify(
                status="error",
                reason="TOO_MANY_ATTEMPTS",
                retry_after_sec=retry_sec,
                message=f"Đăng nhập sai quá {LOGIN_MAX_ATTEMPTS} lần. Vui lòng thử lại sau.",
            ), 429

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_driver_tables(cur)
                    row = _find_driver_by_identifier(cur, identifier)

            if row is None or not check_password_hash(row["password_hash"] or "", password):
                _record_login_fail(rate_key)
                return jsonify(status="error", reason="INVALID_CREDENTIALS", message="Sai thông tin đăng nhập hoặc mật khẩu."), 401

            if row["role"] != "DRIVER":
                return jsonify(status="error", reason="DRIVER_ROLE_REQUIRED", message="Tài khoản không phải tài xế."), 403

            if row["user_status"] != "ACTIVE":
                return jsonify(status="error", reason="ACCOUNT_NOT_ACTIVE", message="Tài khoản tài xế đang bị khóa."), 403

            _clear_login_fails(rate_key)
            access_token, refresh_token = issue_driver_tokens(row["driver_id"], row["user_id"], row["driver_code"])
            return jsonify(
                status="ok",
                access_token=access_token,
                refresh_token=refresh_token,
                driver=_driver_payload(row),
            ), 200
        except Exception as e:
            print("[DRIVER LOGIN ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.post("/api/driver/auth/firebase")
    def driver_firebase_login():
        data = request.get_json(silent=True) or {}
        id_token = str(data.get("id_token", "")).strip()
        if not id_token:
            return jsonify(status="error", reason="MISSING_ID_TOKEN"), 400

        app_instance = _init_firebase_v1()
        if app_instance is None:
            return jsonify(status="error", reason="FIREBASE_NOT_CONFIGURED"), 503

        try:
            from firebase_admin import auth as fb_auth

            decoded = fb_auth.verify_id_token(id_token, app=app_instance)
            phone = str(decoded.get("phone_number") or "").strip()
            variants = _normalize_phone_variants(phone)
            if not variants:
                return jsonify(status="error", reason="PHONE_NOT_IN_TOKEN"), 400

            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_driver_tables(cur)
                    cur.execute(
                        """
                        SELECT
                            u.id AS user_id,
                            u.full_name,
                            u.email,
                            u.role,
                            u.status AS user_status,
                            dp.id AS driver_id,
                            dp.driver_code,
                            dcd.phone
                        FROM driver_contact_devices dcd
                        JOIN driver_profiles dp ON dp.id = dcd.driver_id
                        JOIN users u ON u.id = dp.user_id
                        WHERE REGEXP_REPLACE(COALESCE(dcd.phone, ''), '[^0-9]', '', 'g') = ANY(%s)
                        LIMIT 1
                        """,
                        (variants,),
                    )
                    row = cur.fetchone()

            if row is None:
                return jsonify(status="error", reason="PHONE_NOT_REGISTERED"), 404
            if row["role"] != "DRIVER":
                return jsonify(status="error", reason="DRIVER_ROLE_REQUIRED"), 403
            if row["user_status"] != "ACTIVE":
                return jsonify(status="error", reason="ACCOUNT_NOT_ACTIVE"), 403

            access_token, refresh_token = issue_driver_tokens(row["driver_id"], row["user_id"], row["driver_code"])
            return jsonify(
                status="ok",
                access_token=access_token,
                refresh_token=refresh_token,
                driver=_driver_payload(row),
            ), 200
        except Exception as e:
            print("[DRIVER FIREBASE AUTH ERROR]", repr(e))
            return jsonify(status="error", reason="INVALID_FIREBASE_TOKEN"), 401

    @bp.post("/api/driver/auth/refresh")
    def driver_refresh_token():
        data = request.get_json(silent=True) or {}
        refresh_token = str(data.get("refresh_token", "")).strip()
        if not refresh_token:
            return jsonify(status="error", reason="MISSING_REFRESH_TOKEN"), 400

        try:
            payload = serializer.loads(refresh_token, salt="smartfleet-driver-refresh", max_age=REFRESH_TOKEN_TTL_SEC)
        except SignatureExpired:
            return jsonify(status="error", reason="REFRESH_TOKEN_EXPIRED"), 401
        except BadSignature:
            return jsonify(status="error", reason="INVALID_REFRESH_TOKEN"), 401

        if not isinstance(payload, dict) or payload.get("type") != "driver_refresh":
            return jsonify(status="error", reason="INVALID_TOKEN_TYPE"), 401

        access_token, new_refresh = issue_driver_tokens(
            payload["driver_id"], payload["user_id"], payload["driver_code"]
        )
        return jsonify(status="ok", access_token=access_token, refresh_token=new_refresh), 200

    @bp.post("/api/driver/auth/forgot")
    def driver_forgot_password():
        data = request.get_json(silent=True) or {}
        identifier = str(data.get("identifier") or data.get("email") or "").strip()
        if not identifier:
            return jsonify(status="error", reason="MISSING_IDENTIFIER"), 400

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_driver_tables(cur)
                    row = _find_driver_by_identifier(cur, identifier)
                    if row is None:
                        return jsonify(status="error", reason="DRIVER_NOT_FOUND", message="Không tìm thấy tài khoản tài xế."), 404

                    reset_code = str(secrets.randbelow(900000) + 100000)
                    code_hash = generate_password_hash(reset_code)
                    expires_at = datetime.now(timezone.utc) + timedelta(minutes=RESET_CODE_TTL_MINUTES)

                    cur.execute(
                        "UPDATE driver_password_resets SET used = TRUE WHERE user_id = %s AND used = FALSE",
                        (row["user_id"],),
                    )
                    cur.execute(
                        """
                        INSERT INTO driver_password_resets (user_id, code_hash, expires_at)
                        VALUES (%s, %s, %s)
                        """,
                        (row["user_id"], code_hash, expires_at),
                    )
                    conn.commit()

            fcm_ok = _send_reset_fcm(row["fcm_token"], reset_code)
            return jsonify(
                status="ok",
                sent=True,
                channel="FCM" if fcm_ok else "EMAIL_FALLBACK",
                expires_in_sec=RESET_CODE_TTL_MINUTES * 60,
                message=(
                    "Đã gửi mã đặt lại mật khẩu qua thông báo FCM trên thiết bị."
                    if fcm_ok
                    else "Đã tạo mã đặt lại mật khẩu (hiệu lực 10 phút). Liên hệ Admin nếu chưa bật FCM."
                ),
            ), 200
        except Exception as e:
            print("[DRIVER FORGOT ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.post("/api/driver/auth/reset")
    def driver_reset_password():
        data = request.get_json(silent=True) or {}
        identifier = str(data.get("identifier") or data.get("email") or "").strip()
        code = str(data.get("code", "")).strip()
        new_password = str(data.get("new_password", ""))

        if not identifier or not code or len(new_password) < 6:
            return jsonify(
                status="error",
                reason="INVALID_INPUT",
                message="Cần nhập tài khoản, mã xác nhận 6 số và mật khẩu mới tối thiểu 6 ký tự.",
            ), 400

        reset_key = f"reset:{identifier.lower()}"
        locked, retry_sec = _check_rate_limit(reset_key)
        if locked:
            return jsonify(
                status="error",
                reason="TOO_MANY_ATTEMPTS",
                retry_after_sec=retry_sec,
                message="Nhập sai mã quá nhiều lần. Vui lòng thử lại sau.",
            ), 429

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_driver_tables(cur)
                    row = _find_driver_by_identifier(cur, identifier)
                    if row is None:
                        return jsonify(status="error", reason="DRIVER_NOT_FOUND"), 404

                    cur.execute(
                        """
                        SELECT id, code_hash, expires_at
                        FROM driver_password_resets
                        WHERE user_id = %s AND used = FALSE
                        ORDER BY id DESC
                        LIMIT 1
                        """,
                        (row["user_id"],),
                    )
                    reset_row = cur.fetchone()
                    if reset_row is None:
                        return jsonify(status="error", reason="RESET_NOT_FOUND"), 404
                    if reset_row["expires_at"] <= datetime.now(timezone.utc):
                        return jsonify(status="error", reason="RESET_CODE_EXPIRED"), 400
                    if not check_password_hash(reset_row["code_hash"], code):
                        _record_login_fail(reset_key)
                        return jsonify(status="error", reason="RESET_CODE_INVALID"), 400

                    cur.execute(
                        "UPDATE users SET password_hash = %s WHERE id = %s",
                        (generate_password_hash(new_password), row["user_id"]),
                    )
                    cur.execute("UPDATE driver_password_resets SET used = TRUE WHERE id = %s", (reset_row["id"],))
                    conn.commit()

            _clear_login_fails(identifier.lower())
            _clear_login_fails(reset_key)
            return jsonify(status="ok", reset=True, message="Đổi mật khẩu thành công."), 200
        except Exception as e:
            print("[DRIVER RESET ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    # ========================================================
    # 1b. CHANGE PASSWORD WHILE LOGGED IN (CODE VIA FCM)
    # ========================================================

    @bp.post("/api/me/password/request-code")
    @driver_api_required
    def me_password_request_code():
        user_id = g.driver["user_id"]
        driver_id = g.driver["driver_id"]

        now = datetime.now(timezone.utc)
        last = _CODE_REQUEST_LAST.get(user_id)
        if last is not None:
            wait = CODE_REQUEST_COOLDOWN_SEC - int((now - last).total_seconds())
            if wait > 0:
                return jsonify(
                    status="error",
                    reason="TOO_FREQUENT",
                    retry_after_sec=wait,
                    message=f"Vui lòng đợi {wait} giây trước khi yêu cầu mã mới.",
                ), 429

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_driver_tables(cur)
                    cur.execute(
                        "SELECT fcm_token FROM driver_contact_devices WHERE driver_id = %s",
                        (driver_id,),
                    )
                    device = cur.fetchone()
                    fcm_token = (device or {}).get("fcm_token")
                    if not str(fcm_token or "").strip():
                        return jsonify(
                            status="error",
                            reason="NO_NOTIFICATION_CHANNEL",
                            message="Thiết bị chưa bật thông báo. Mở Cài đặt, đồng bộ FCM rồi thử lại.",
                        ), 409

                    code = str(secrets.randbelow(900000) + 100000)
                    expires_at = now + timedelta(minutes=RESET_CODE_TTL_MINUTES)
                    cur.execute(
                        "UPDATE driver_password_resets SET used = TRUE WHERE user_id = %s AND used = FALSE",
                        (user_id,),
                    )
                    cur.execute(
                        """
                        INSERT INTO driver_password_resets (user_id, code_hash, expires_at)
                        VALUES (%s, %s, %s)
                        RETURNING id
                        """,
                        (user_id, generate_password_hash(code), expires_at),
                    )
                    reset_id = cur.fetchone()["id"]
                    conn.commit()

                    if not _send_reset_fcm(fcm_token, code, purpose="đổi"):
                        cur.execute("UPDATE driver_password_resets SET used = TRUE WHERE id = %s", (reset_id,))
                        conn.commit()
                        return jsonify(
                            status="error",
                            reason="CODE_DELIVERY_FAILED",
                            message="Không gửi được mã xác nhận tới thiết bị. Vui lòng thử lại.",
                        ), 502

            _CODE_REQUEST_LAST[user_id] = now
            return jsonify(
                status="ok",
                sent=True,
                channel="FCM",
                expires_in_sec=RESET_CODE_TTL_MINUTES * 60,
                message="Đã gửi mã xác nhận qua thông báo trên thiết bị.",
            ), 200
        except Exception as e:
            print("[ME PASSWORD REQUEST ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.post("/api/me/password/confirm")
    @driver_api_required
    def me_password_confirm():
        user_id = g.driver["user_id"]
        data = request.get_json(silent=True) or {}
        code = str(data.get("code", "")).strip()
        new_password = str(data.get("new_password", ""))
        confirm_password = str(data.get("confirm_password", ""))

        if not re.fullmatch(r"\d{6}", code):
            return jsonify(status="error", reason="INVALID_CODE_FORMAT", message="Mã xác nhận gồm 6 chữ số."), 400
        pw_error = _password_error(new_password, confirm_password)
        if pw_error:
            return jsonify(status="error", reason="INVALID_PASSWORD", message=pw_error), 400

        key = f"pwchg:{user_id}"
        locked, retry_sec = _check_rate_limit(key)
        if locked:
            return jsonify(
                status="error",
                reason="TOO_MANY_ATTEMPTS",
                retry_after_sec=retry_sec,
                message="Nhập sai mã quá nhiều lần. Vui lòng thử lại sau.",
            ), 429

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_driver_tables(cur)
                    cur.execute(
                        """
                        SELECT id, code_hash, expires_at
                        FROM driver_password_resets
                        WHERE user_id = %s AND used = FALSE
                        ORDER BY id DESC
                        LIMIT 1
                        """,
                        (user_id,),
                    )
                    reset_row = cur.fetchone()
                    if reset_row is None:
                        return jsonify(status="error", reason="RESET_NOT_FOUND", message="Chưa có mã xác nhận. Hãy yêu cầu mã mới."), 404
                    if reset_row["expires_at"] <= datetime.now(timezone.utc):
                        return jsonify(status="error", reason="RESET_CODE_EXPIRED", message="Mã xác nhận đã hết hạn."), 400
                    if not check_password_hash(reset_row["code_hash"], code):
                        _record_login_fail(key)
                        return jsonify(status="error", reason="RESET_CODE_INVALID", message="Mã xác nhận không đúng."), 400

                    cur.execute("SELECT password_hash FROM users WHERE id = %s", (user_id,))
                    user_row = cur.fetchone()
                    if user_row is None:
                        return jsonify(status="error", reason="USER_NOT_FOUND"), 404
                    if check_password_hash(user_row["password_hash"] or "", new_password):
                        return jsonify(
                            status="error",
                            reason="SAME_PASSWORD",
                            message="Mật khẩu mới phải khác mật khẩu hiện tại.",
                        ), 400

                    cur.execute(
                        "UPDATE users SET password_hash = %s WHERE id = %s",
                        (generate_password_hash(new_password), user_id),
                    )
                    cur.execute("UPDATE driver_password_resets SET used = TRUE WHERE id = %s", (reset_row["id"],))
                    conn.commit()

            _clear_login_fails(key)
            return jsonify(status="ok", changed=True, message="Đổi mật khẩu thành công."), 200
        except Exception as e:
            print("[ME PASSWORD CONFIRM ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    # ========================================================
    # 2. DRIVER TRIPS, ROUTE, STOPS, HISTORY & ACTIVE OTP
    # ========================================================

    @bp.get("/api/me/trips/today")
    @driver_api_required
    def me_trips_today():
        driver_id = g.driver["driver_id"]
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_driver_tables(cur)
                    cur.execute(
                        """
                        SELECT
                            t.id,
                            t.trip_code,
                            t.status,
                            t.origin_name,
                            t.destination_name,
                            t.started_at,
                            v.id AS vehicle_id,
                            v.vehicle_code,
                            v.device_id
                        FROM trips t
                        JOIN vehicles v ON v.id = t.vehicle_id
                        WHERE t.driver_id = %s
                          AND (
                              t.status IN ('IN_PROGRESS', 'ASSIGNED', 'READY')
                              OR (t.started_at IS NOT NULL AND t.started_at::date = CURRENT_DATE)
                          )
                        ORDER BY
                            CASE WHEN t.status = 'IN_PROGRESS' THEN 0 WHEN t.status IN ('ASSIGNED', 'READY') THEN 1 ELSE 2 END,
                            t.id DESC
                        LIMIT 20
                        """,
                        (driver_id,),
                    )
                    trips = cur.fetchall()

                    trip_ids = [t["id"] for t in trips]
                    stops_by_trip = {}
                    if trip_ids:
                        cur.execute(
                            """
                            SELECT id, trip_id, stop_order, stop_type, name, latitude, longitude, status, notes
                            FROM trip_stops
                            WHERE trip_id = ANY(%s)
                            ORDER BY trip_id ASC, stop_order ASC, id ASC
                            """,
                            (trip_ids,),
                        )
                        for s in cur.fetchall():
                            stops_by_trip.setdefault(s["trip_id"], []).append(s)

            result = []
            for t in trips:
                item = dict(t)
                item["started_at"] = t["started_at"].isoformat() if t["started_at"] else None
                item["stops"] = stops_by_trip.get(t["id"], [])
                result.append(item)

            return jsonify(status="ok", count=len(result), trips=result), 200
        except Exception as e:
            print("[ME TRIPS TODAY ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.get("/api/me/route/<int:trip_id>")
    @driver_api_required
    def me_trip_route(trip_id):
        driver_id = g.driver["driver_id"]
        try:
            gps_limit = int(request.args.get("limit", ROUTE_DEFAULT_LIMIT))
        except (TypeError, ValueError):
            gps_limit = ROUTE_DEFAULT_LIMIT
        gps_limit = max(50, min(gps_limit, ROUTE_MAX_LIMIT))
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_driver_tables(cur)
                    cur.execute(
                        """
                        SELECT
                            t.id,
                            t.trip_code,
                            t.status,
                            t.origin_name,
                            t.destination_name,
                            t.started_at,
                            v.vehicle_code,
                            v.device_id
                        FROM trips t
                        JOIN vehicles v ON v.id = t.vehicle_id
                        WHERE t.id = %s AND t.driver_id = %s
                        LIMIT 1
                        """,
                        (trip_id, driver_id),
                    )
                    trip = cur.fetchone()
                    if trip is None:
                        return jsonify(status="error", reason="TRIP_NOT_FOUND"), 404

                    cur.execute(
                        """
                        SELECT id, trip_id, stop_order, stop_type, name, latitude, longitude, status, notes
                        FROM trip_stops
                        WHERE trip_id = %s
                        ORDER BY stop_order ASC, id ASC
                        """,
                        (trip_id,),
                    )
                    stops = cur.fetchall()

                    cur.execute(
                        """
                        SELECT latitude, longitude, speed_kmh, recorded_at
                        FROM (
                            SELECT latitude, longitude, speed_kmh, recorded_at
                            FROM gps_logs
                            WHERE trip_id = %s
                            ORDER BY recorded_at DESC
                            LIMIT %s
                        ) sub
                        ORDER BY recorded_at ASC
                        """,
                        (trip_id, gps_limit),
                    )
                    gps_rows = cur.fetchall()

            trip_data = dict(trip)
            trip_data["started_at"] = trip["started_at"].isoformat() if trip["started_at"] else None
            gps_points = [
                {
                    "latitude": float(g_row["latitude"]),
                    "longitude": float(g_row["longitude"]),
                    "speed_kmh": float(g_row["speed_kmh"] or 0.0),
                    "recorded_at": g_row["recorded_at"].isoformat() if g_row["recorded_at"] else None,
                }
                for g_row in gps_rows
                if g_row["latitude"] is not None and g_row["longitude"] is not None
            ]
            return jsonify(status="ok", trip=trip_data, stops=stops, gps_points=gps_points), 200
        except Exception as e:
            print("[ME TRIP ROUTE ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.put("/api/me/stops/<int:stop_id>")
    @driver_api_required
    def me_update_stop(stop_id):
        driver_id = g.driver["driver_id"]
        data = request.get_json(silent=True) or {}
        status = str(data.get("status", "")).strip().upper()
        if status not in ("PENDING", "ARRIVED", "DELIVERED"):
            return jsonify(status="error", reason="INVALID_STATUS"), 400

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_driver_tables(cur)
                    cur.execute(
                        """
                        UPDATE trip_stops ts
                        SET status = %s
                        FROM trips t
                        WHERE ts.id = %s AND t.id = ts.trip_id AND t.driver_id = %s
                        RETURNING ts.id, ts.trip_id, ts.name, ts.status
                        """,
                        (status, stop_id, driver_id),
                    )
                    updated = cur.fetchone()
                    if updated is None:
                        return jsonify(status="error", reason="STOP_NOT_FOUND"), 404
                    conn.commit()
            return jsonify(status="ok", updated=True, stop=updated), 200
        except Exception as e:
            print("[ME UPDATE STOP ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.get("/api/me/history")
    @driver_api_required
    def me_history():
        driver_id = g.driver["driver_id"]
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        SELECT
                            t.id,
                            t.trip_code,
                            t.status,
                            t.origin_name,
                            t.destination_name,
                            t.started_at,
                            v.vehicle_code,
                            v.device_id,
                            COUNT(g.id) AS gps_count
                        FROM trips t
                        JOIN vehicles v ON v.id = t.vehicle_id
                        LEFT JOIN gps_logs g ON g.trip_id = t.id
                        WHERE t.driver_id = %s
                        GROUP BY t.id, v.vehicle_code, v.device_id
                        ORDER BY t.id DESC
                        LIMIT 30
                        """,
                        (driver_id,),
                    )
                    rows = cur.fetchall()

            history = []
            for r in rows:
                item = dict(r)
                item["started_at"] = r["started_at"].isoformat() if r["started_at"] else None
                item["gps_count"] = int(r["gps_count"] or 0)
                history.append(item)
            return jsonify(status="ok", count=len(history), trips=history), 200
        except Exception as e:
            print("[ME HISTORY ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.get("/api/me/trips/<int:trip_id>/live")
    @driver_api_required
    def me_trip_live(trip_id):
        driver_id = g.driver["driver_id"]
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        SELECT t.id, t.trip_code, t.status, v.vehicle_code
                        FROM trips t
                        JOIN vehicles v ON v.id = t.vehicle_id
                        WHERE t.id = %s AND t.driver_id = %s
                        LIMIT 1
                        """,
                        (trip_id, driver_id),
                    )
                    trip = cur.fetchone()
                    if trip is None:
                        return jsonify(status="error", reason="TRIP_NOT_FOUND"), 404

                    cur.execute(
                        """
                        SELECT latitude, longitude, speed_kmh, satellites, recorded_at
                        FROM gps_logs
                        WHERE trip_id = %s AND latitude IS NOT NULL AND longitude IS NOT NULL
                        ORDER BY recorded_at DESC, id DESC
                        LIMIT 2
                        """,
                        (trip_id,),
                    )
                    rows = cur.fetchall()

            trip_data = {
                "id": trip["id"],
                "trip_code": trip["trip_code"],
                "status": trip["status"],
                "vehicle_code": trip["vehicle_code"],
            }
            if not rows:
                return jsonify(status="ok", found=False, trip=trip_data), 200

            last = rows[0]
            lat = float(last["latitude"])
            lng = float(last["longitude"])
            heading = None
            if len(rows) > 1:
                prev_lat = float(rows[1]["latitude"])
                prev_lng = float(rows[1]["longitude"])
                if abs(prev_lat - lat) > 1e-6 or abs(prev_lng - lng) > 1e-6:
                    heading = round(_bearing_deg(prev_lat, prev_lng, lat, lng), 1)

            recorded_at = last["recorded_at"]
            age_sec = None
            if recorded_at is not None:
                if recorded_at.tzinfo is None:
                    recorded_at = recorded_at.replace(tzinfo=timezone.utc)
                age_sec = max(0, int((datetime.now(timezone.utc) - recorded_at).total_seconds()))

            return jsonify(
                status="ok",
                found=True,
                trip=trip_data,
                location={
                    "latitude": lat,
                    "longitude": lng,
                    "speed_kmh": float(last["speed_kmh"] or 0.0),
                    "satellites": last["satellites"],
                    "heading_deg": heading,
                    "recorded_at": recorded_at.isoformat() if recorded_at else None,
                    "age_sec": age_sec,
                    "stale": age_sec is None or age_sec > LIVE_STALE_AFTER_SEC,
                },
            ), 200
        except Exception as e:
            print("[ME TRIP LIVE ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    # ========================================================
    # 2b. DROWSINESS EVENTS (DRIVER-SIDE VIEW; HIDE ONLY AFFECTS THIS DRIVER)
    # ========================================================

    def _snapshots_for(device_id, cache):
        if not device_id or camera_history_dir is None or read_json_safe is None:
            return []
        if not _SAFE_DEVICE_RE.match(str(device_id)):
            return []
        if device_id not in cache:
            raw = read_json_safe(os.path.join(camera_history_dir, device_id, "index.json"))
            cache[device_id] = raw if isinstance(raw, list) else []
        return cache[device_id]

    @bp.get("/api/me/drowsiness-events")
    @driver_api_required
    def me_drowsiness_events():
        driver_id = g.driver["driver_id"]
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_driver_tables(cur)
                    cur.execute(
                        """
                        SELECT
                            al.id,
                            al.reason,
                            al.created_at,
                            al.trip_id,
                            t.trip_code,
                            v.vehicle_code,
                            v.device_id,
                            gp.latitude,
                            gp.longitude
                        FROM access_logs al
                        LEFT JOIN driver_hidden_alerts h
                               ON h.access_log_id = al.id AND h.driver_id = %s
                        LEFT JOIN trips t ON t.id = al.trip_id
                        LEFT JOIN vehicles v ON v.id = al.vehicle_id
                        LEFT JOIN LATERAL (
                            SELECT g.latitude, g.longitude
                            FROM gps_logs g
                            WHERE g.vehicle_id = al.vehicle_id
                            ORDER BY ABS(EXTRACT(EPOCH FROM (g.recorded_at - al.created_at))) ASC
                            LIMIT 1
                        ) gp ON TRUE
                        WHERE al.event = 'DROWSINESS_ALERT'
                          AND al.driver_id = %s
                          AND h.access_log_id IS NULL
                        ORDER BY al.created_at DESC
                        LIMIT %s
                        """,
                        (driver_id, driver_id, DROWSY_EVENTS_LIMIT),
                    )
                    rows = cur.fetchall()

            cache = {}
            events = []
            for r in rows:
                snap = _best_snapshot(_snapshots_for(r["device_id"], cache), r["created_at"])
                events.append(
                    {
                        "id": r["id"],
                        "trip_id": r["trip_id"],
                        "trip_code": r["trip_code"],
                        "vehicle_code": r["vehicle_code"],
                        "reason": r["reason"] or "",
                        "latitude": float(r["latitude"]) if r["latitude"] is not None else None,
                        "longitude": float(r["longitude"]) if r["longitude"] is not None else None,
                        "has_image": snap is not None,
                        "image_url": f"/api/me/drowsiness-events/{r['id']}/image" if snap is not None else None,
                        "perclos": snap.get("perclos") if snap else None,
                        "created_at": r["created_at"].isoformat() if r["created_at"] else None,
                    }
                )
            return jsonify(status="ok", count=len(events), events=events), 200
        except Exception as e:
            print("[ME DROWSY EVENTS ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.get("/api/me/drowsiness-events/<int:log_id>/image")
    @driver_api_required
    def me_drowsiness_image(log_id):
        driver_id = g.driver["driver_id"]
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_driver_tables(cur)
                    cur.execute(
                        """
                        SELECT al.created_at, v.device_id
                        FROM access_logs al
                        LEFT JOIN driver_hidden_alerts h
                               ON h.access_log_id = al.id AND h.driver_id = %s
                        LEFT JOIN vehicles v ON v.id = al.vehicle_id
                        WHERE al.id = %s
                          AND al.event = 'DROWSINESS_ALERT'
                          AND al.driver_id = %s
                          AND h.access_log_id IS NULL
                        LIMIT 1
                        """,
                        (driver_id, log_id, driver_id),
                    )
                    row = cur.fetchone()
            if row is None:
                return jsonify(status="error", reason="EVENT_NOT_FOUND"), 404

            snap = _best_snapshot(_snapshots_for(row["device_id"], {}), row["created_at"])
            filename = str((snap or {}).get("filename") or "")
            if not snap or not _SAFE_FILENAME_RE.match(filename) or ".." in filename:
                return jsonify(status="error", reason="IMAGE_NOT_FOUND"), 404

            img_path = os.path.join(camera_history_dir, row["device_id"], filename)
            if not os.path.isfile(img_path):
                return jsonify(status="error", reason="IMAGE_NOT_FOUND"), 404
            with open(img_path, "rb") as f:
                jpeg = f.read()
            return Response(
                jpeg,
                mimetype="image/jpeg",
                headers={"Cache-Control": "private, max-age=3600"},
            )
        except Exception as e:
            print("[ME DROWSY IMAGE ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.delete("/api/me/drowsiness-events/<int:log_id>")
    @driver_api_required
    def me_hide_drowsiness_event(log_id):
        driver_id = g.driver["driver_id"]
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_driver_tables(cur)
                    cur.execute(
                        """
                        SELECT 1 FROM access_logs
                        WHERE id = %s AND event = 'DROWSINESS_ALERT' AND driver_id = %s
                        """,
                        (log_id, driver_id),
                    )
                    if cur.fetchone() is None:
                        return jsonify(status="error", reason="EVENT_NOT_FOUND"), 404
                    cur.execute(
                        """
                        INSERT INTO driver_hidden_alerts (access_log_id, driver_id)
                        VALUES (%s, %s)
                        ON CONFLICT (access_log_id, driver_id) DO NOTHING
                        """,
                        (log_id, driver_id),
                    )
                    conn.commit()
            return jsonify(status="ok", hidden=True, id=log_id), 200
        except Exception as e:
            print("[ME DROWSY HIDE ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.get("/api/me/otp/active")
    @driver_api_required
    def me_active_otp():
        driver_code = str(g.driver.get("driver_code", "")).strip().upper()
        if not driver_code:
            return jsonify(status="ok", found=False), 200
        cache = _read_live_otp_cache()
        item = cache.get(driver_code)
        now_iso = datetime.now(timezone.utc).isoformat()
        if not isinstance(item, dict) or str(item.get("expires_at", "")) <= now_iso:
            return jsonify(status="ok", found=False), 200
        return jsonify(status="ok", found=True, **item), 200

    @bp.post("/api/me/trips/<int:trip_id>/start")
    @driver_api_required
    def me_start_trip(trip_id):
        driver_id = g.driver["driver_id"]
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        SELECT id, vehicle_id, status
                        FROM trips
                        WHERE id = %s AND driver_id = %s
                        FOR UPDATE
                        """,
                        (trip_id, driver_id),
                    )
                    trip = cur.fetchone()
                    if trip is None:
                        return jsonify(status="error", started=False, reason="TRIP_NOT_FOUND"), 404

                    if trip["status"] == "IN_PROGRESS":
                        return jsonify(
                            status="ok",
                            started=True,
                            already_started=True,
                            trip_id=trip_id,
                            trip_status="IN_PROGRESS",
                        ), 200

                    if trip["status"] not in ("ASSIGNED", "READY"):
                        return jsonify(
                            status="error",
                            started=False,
                            reason="INVALID_TRIP_STATUS",
                            trip_status=trip["status"],
                        ), 400

                    cur.execute(
                        """
                        UPDATE trips
                        SET status = 'IN_PROGRESS',
                            started_at = COALESCE(started_at, NOW())
                        WHERE id = %s
                        """,
                        (trip_id,),
                    )
                    cur.execute(
                        "UPDATE vehicles SET status = 'IN_TRIP' WHERE id = %s",
                        (trip["vehicle_id"],),
                    )
                    conn.commit()
            return jsonify(status="ok", started=True, trip_id=trip_id, trip_status="IN_PROGRESS"), 200
        except Exception as e:
            print("[ME START TRIP ERROR]", repr(e))
            return jsonify(status="error", started=False, reason="SERVER_ERROR"), 500

    @bp.post("/api/me/trips/<int:trip_id>/complete")
    @driver_api_required
    def me_complete_trip(trip_id):
        driver_id = g.driver["driver_id"]
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        SELECT id, vehicle_id, status
                        FROM trips
                        WHERE id = %s AND driver_id = %s
                        FOR UPDATE
                        """,
                        (trip_id, driver_id),
                    )
                    trip = cur.fetchone()
                    if trip is None:
                        return jsonify(status="error", completed=False, reason="TRIP_NOT_FOUND"), 404

                    if trip["status"] == "COMPLETED":
                        return jsonify(
                            status="ok",
                            completed=True,
                            already_completed=True,
                            trip_id=trip_id,
                            trip_status="COMPLETED",
                        ), 200

                    if trip["status"] != "IN_PROGRESS":
                        return jsonify(
                            status="error",
                            completed=False,
                            reason="INVALID_TRIP_STATUS",
                            trip_status=trip["status"],
                        ), 400

                    cur.execute(
                        """
                        UPDATE trips
                        SET status = 'COMPLETED',
                            completed_at = NOW()
                        WHERE id = %s
                        """,
                        (trip_id,),
                    )
                    cur.execute(
                        "UPDATE vehicles SET status = 'AVAILABLE' WHERE id = %s",
                        (trip["vehicle_id"],),
                    )
                    conn.commit()
            return jsonify(status="ok", completed=True, trip_id=trip_id, trip_status="COMPLETED"), 200
        except Exception as e:
            print("[ME COMPLETE TRIP ERROR]", repr(e))
            return jsonify(status="error", completed=False, reason="SERVER_ERROR"), 500

    return bp
