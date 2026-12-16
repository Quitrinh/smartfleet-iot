import base64
import json
import os
import re
import secrets
from datetime import datetime, timedelta, timezone

from flask import Blueprint, jsonify, request
from werkzeug.security import check_password_hash, generate_password_hash

LIVE_OTP_CACHE_PATH = "/tmp/smartfleet_otp_live.json"
OTP_EXPIRY_MINUTES = 3
CARD_LOCKOUT_MINUTES = 15
MAX_OTP_ATTEMPTS = 3


def _compact_uid(raw_uid):
    return re.sub(r"[^0-9A-Za-z]", "", str(raw_uid or "")).upper()


def _ensure_otp_tables(cur):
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
        CREATE TABLE IF NOT EXISTS otp_requests (
            id SERIAL PRIMARY KEY,
            driver_id INTEGER NOT NULL,
            vehicle_id INTEGER NOT NULL,
            rfid_uid TEXT NOT NULL,
            otp_hash TEXT NOT NULL,
            expires_at TIMESTAMPTZ NOT NULL,
            attempts INTEGER NOT NULL DEFAULT 0,
            max_attempts INTEGER NOT NULL DEFAULT 3,
            status TEXT NOT NULL DEFAULT 'PENDING',
            delivery_channel TEXT NOT NULL DEFAULT 'APP',
            created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
        )
        """
    )
    cur.execute(
        """
        CREATE TABLE IF NOT EXISTS rfid_lockouts (
            rfid_compact TEXT PRIMARY KEY,
            locked_until TIMESTAMPTZ NOT NULL,
            reason TEXT,
            updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
        )
        """
    )


def _read_live_otp_cache():
    if not os.path.isfile(LIVE_OTP_CACHE_PATH):
        return {}
    try:
        with open(LIVE_OTP_CACHE_PATH, "r", encoding="utf-8") as f:
            data = json.load(f)
            return data if isinstance(data, dict) else {}
    except Exception:
        return {}


def _write_live_otp_cache(cache):
    tmp = LIVE_OTP_CACHE_PATH + ".tmp"
    try:
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(cache, f)
        os.replace(tmp, LIVE_OTP_CACHE_PATH)
    except Exception:
        pass


def _save_live_otp_preview(driver_code, otp_code, expires_at_iso, vehicle_code, channel):
    cache = _read_live_otp_cache()
    now_iso = datetime.now(timezone.utc).isoformat()
    cleaned = {
        k: v for k, v in cache.items()
        if isinstance(v, dict) and str(v.get("expires_at", "")) > now_iso
    }
    cleaned[driver_code] = {
        "driver_code": driver_code,
        "otp_code": otp_code,
        "expires_at": expires_at_iso,
        "vehicle_code": vehicle_code,
        "channel": channel,
    }
    _write_live_otp_cache(cleaned)


def _clear_live_otp_preview(driver_code):
    cache = _read_live_otp_cache()
    if driver_code in cache:
        cache.pop(driver_code, None)
        _write_live_otp_cache(cache)


_FIREBASE_APP = None
_FIREBASE_PROJECT_ID = ""
_FIREBASE_ERROR = ""
_FIREBASE_INIT_ATTEMPTED = False


def _load_firebase_service_account():
    raw_json = os.environ.get("FIREBASE_SERVICE_ACCOUNT_JSON", "").strip()
    if raw_json:
        if not raw_json.startswith("{"):
            try:
                raw_json = base64.b64decode(raw_json).decode("utf-8")
            except Exception as e:
                return None, f"INVALID_BASE64_FIREBASE_JSON: {e}"
        try:
            info = json.loads(raw_json)
            if isinstance(info, dict):
                return info, ""
            return None, "FIREBASE_SERVICE_ACCOUNT_JSON_NOT_OBJECT"
        except Exception as e:
            return None, f"INVALID_FIREBASE_SERVICE_ACCOUNT_JSON: {e}"

    cred_path = (
        os.environ.get("FIREBASE_CREDENTIALS_PATH", "").strip()
        or os.environ.get("GOOGLE_APPLICATION_CREDENTIALS", "").strip()
    )
    if cred_path:
        if not os.path.isfile(cred_path):
            return None, f"FIREBASE_CRED_FILE_NOT_FOUND: {cred_path}"
        try:
            with open(cred_path, "r", encoding="utf-8") as f:
                info = json.load(f)
            if isinstance(info, dict):
                return info, ""
            return None, "FIREBASE_CRED_FILE_NOT_OBJECT"
        except Exception as e:
            return None, f"INVALID_FIREBASE_CRED_FILE: {e}"

    return None, "MISSING_FIREBASE_CREDENTIALS"


def _init_firebase_v1():
    global _FIREBASE_APP, _FIREBASE_PROJECT_ID, _FIREBASE_ERROR, _FIREBASE_INIT_ATTEMPTED
    if _FIREBASE_APP is not None:
        return _FIREBASE_APP
    if _FIREBASE_INIT_ATTEMPTED:
        return None

    _FIREBASE_INIT_ATTEMPTED = True
    info, err = _load_firebase_service_account()
    if info is None:
        _FIREBASE_ERROR = err or "MISSING_FIREBASE_CREDENTIALS"
        return None

    try:
        import firebase_admin
        from firebase_admin import credentials
    except ImportError:
        _FIREBASE_ERROR = "FIREBASE_ADMIN_NOT_INSTALLED"
        return None

    try:
        try:
            _FIREBASE_APP = firebase_admin.get_app()
        except ValueError:
            cred = credentials.Certificate(info)
            _FIREBASE_APP = firebase_admin.initialize_app(cred)
        _FIREBASE_PROJECT_ID = str(info.get("project_id", "")).strip()
        _FIREBASE_ERROR = ""
        return _FIREBASE_APP
    except Exception as e:
        _FIREBASE_ERROR = f"FIREBASE_INIT_ERROR: {e}"
        print("[FIREBASE INIT ERROR]", repr(e))
        return None


def _get_firebase_status():
    app_instance = _init_firebase_v1()
    configured = app_instance is not None
    return {
        "configured": configured,
        "mode": "FCM_V1" if configured else "NOT_CONFIGURED",
        "project_id": _FIREBASE_PROJECT_ID if configured else "",
        "error": "" if configured else (_FIREBASE_ERROR or "NOT_CONFIGURED"),
    }


def _send_fcm_push(fcm_token, otp_code, vehicle_code):
    token = str(fcm_token or "").strip()
    if not token:
        return False, "NO_TOKEN"

    app_instance = _init_firebase_v1()
    if app_instance is None:
        return False, _FIREBASE_ERROR or "MISSING_FIREBASE_CREDENTIALS"

    try:
        from firebase_admin import messaging

        msg = messaging.Message(
            token=token,
            notification=messaging.Notification(
                title="SmartFleet - Mã OTP mở khóa xe",
                body=f"Mã OTP cho xe {vehicle_code} là {otp_code} (hiệu lực 3 phút).",
            ),
            data={
                "type": "TRIP_OTP",
                "otp": str(otp_code),
                "vehicle_code": str(vehicle_code),
                "expires_in_sec": str(OTP_EXPIRY_MINUTES * 60),
            },
            android=messaging.AndroidConfig(priority="high"),
        )
        message_id = messaging.send(msg, app=app_instance)
        return True, str(message_id)
    except Exception as e:
        print("[FCM V1 PUSH ERROR]", repr(e))
        return False, str(e)


def create_otp_blueprint(get_db_connection, admin_api_required, write_access_log):
    bp = Blueprint("smartfleet_otp", __name__)

    # ========================================================
    # 1. DEVICE REQUESTS OTP AFTER RFID CARD SCAN
    # POST /api/device/auth/card
    # ========================================================

    @bp.post("/api/device/auth/card")
    def device_auth_card():
        data = request.get_json(silent=True) or {}
        device_id = str(data.get("device_id", "")).strip()
        rfid_uid = str(data.get("rfid_uid", "")).strip().upper()
        compact_rfid = _compact_uid(rfid_uid)

        if not device_id or not compact_rfid:
            return jsonify(status="error", ok=False, reason="MISSING_FIELDS"), 400

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_otp_tables(cur)

                    cur.execute(
                        "SELECT id, vehicle_code, device_id, status FROM vehicles WHERE device_id = %s",
                        (device_id,),
                    )
                    vehicle = cur.fetchone()
                    if vehicle is None:
                        return jsonify(status="ok", ok=False, reason="VEHICLE_NOT_FOUND"), 200
                    if vehicle["status"] == "DISABLED":
                        return jsonify(status="ok", ok=False, reason="VEHICLE_DISABLED"), 200

                    cur.execute(
                        "SELECT locked_until FROM rfid_lockouts WHERE rfid_compact = %s",
                        (compact_rfid,),
                    )
                    lock_row = cur.fetchone()
                    if lock_row and lock_row["locked_until"] > datetime.now(timezone.utc):
                        write_access_log(cur, None, vehicle["id"], None, rfid_uid, "OTP_REQUEST", False, "CARD_LOCKED_15M")
                        conn.commit()
                        return jsonify(status="ok", ok=False, reason="CARD_LOCKED_15M"), 200

                    cur.execute(
                        """
                        SELECT
                            r.id AS rfid_id,
                            r.uid AS rfid_uid,
                            r.status AS rfid_status,
                            dp.id AS driver_id,
                            dp.driver_code,
                            u.full_name,
                            u.role,
                            u.status AS user_status,
                            dcd.phone,
                            dcd.fcm_token
                        FROM rfid_cards r
                        JOIN driver_profiles dp ON dp.id = r.driver_id
                        JOIN users u ON u.id = dp.user_id
                        LEFT JOIN driver_contact_devices dcd ON dcd.driver_id = dp.id
                        WHERE REPLACE(REPLACE(REPLACE(UPPER(r.uid), ' ', ''), ':', ''), '-', '') = %s
                        """,
                        (compact_rfid,),
                    )
                    driver = cur.fetchone()
                    if driver is None:
                        write_access_log(cur, None, vehicle["id"], None, rfid_uid, "OTP_REQUEST", False, "RFID_NOT_FOUND")
                        conn.commit()
                        return jsonify(status="ok", ok=False, reason="RFID_NOT_FOUND"), 200

                    if driver["rfid_status"] != "ACTIVE":
                        write_access_log(cur, driver["driver_id"], vehicle["id"], None, rfid_uid, "OTP_REQUEST", False, "RFID_NOT_ACTIVE")
                        conn.commit()
                        return jsonify(status="ok", ok=False, reason="RFID_NOT_ACTIVE"), 200

                    if driver["user_status"] != "ACTIVE":
                        write_access_log(cur, driver["driver_id"], vehicle["id"], None, rfid_uid, "OTP_REQUEST", False, "DRIVER_NOT_ACTIVE")
                        conn.commit()
                        return jsonify(status="ok", ok=False, reason="DRIVER_NOT_ACTIVE"), 200

                    otp_code = str(secrets.randbelow(900000) + 100000)
                    otp_hash = generate_password_hash(otp_code)
                    expires_at = datetime.now(timezone.utc) + timedelta(minutes=OTP_EXPIRY_MINUTES)

                    cur.execute(
                        """
                        UPDATE otp_requests
                        SET status = 'EXPIRED'
                        WHERE driver_id = %s AND status = 'PENDING'
                        """,
                        (driver["driver_id"],),
                    )

                    fcm_sent, _fcm_info = _send_fcm_push(driver["fcm_token"], otp_code, vehicle["vehicle_code"])
                    phone = str(driver["phone"] or "").strip()
                    always_sms = os.environ.get("OTP_ALWAYS_SEND_SMS", "1").strip() != "0"

                    if always_sms:
                        sms_fallback = bool(phone)
                    else:
                        sms_fallback = bool(phone) and not fcm_sent

                    if fcm_sent and sms_fallback:
                        channel = "FCM+SMS"
                    elif fcm_sent:
                        channel = "FCM"
                    elif sms_fallback:
                        channel = "SMS"
                    else:
                        channel = "APP"

                    cur.execute(
                        """
                        INSERT INTO otp_requests (
                            driver_id, vehicle_id, rfid_uid, otp_hash, expires_at, delivery_channel
                        )
                        VALUES (%s, %s, %s, %s, %s, %s)
                        RETURNING id
                        """,
                        (driver["driver_id"], vehicle["id"], rfid_uid, otp_hash, expires_at, channel),
                    )
                    otp_req_id = cur.fetchone()["id"]

                    write_access_log(
                        cur,
                        driver["driver_id"],
                        vehicle["id"],
                        None,
                        rfid_uid,
                        "OTP_ISSUED",
                        True,
                        f"CHANNEL={channel}",
                    )
                    conn.commit()

            _save_live_otp_preview(
                driver["driver_code"],
                otp_code,
                expires_at.isoformat(),
                vehicle["vehicle_code"],
                channel,
            )

            sms_msg = f"SmartFleet OTP: {otp_code}. Hieu luc 3 phut cho xe {vehicle['vehicle_code']}."
            return jsonify(
                status="ok",
                ok=True,
                reason="OTP_SENT",
                otp_request_id=otp_req_id,
                expires_in_sec=OTP_EXPIRY_MINUTES * 60,
                driver_code=driver["driver_code"],
                driver_name=driver["full_name"],
                delivery_channel=channel,
                fcm_sent=fcm_sent,
                sms_fallback=sms_fallback,
                sms_phone=phone if sms_fallback else "",
                sms_message=sms_msg if sms_fallback else "",
            ), 200
        except Exception as e:
            print("[DEVICE AUTH CARD ERROR]", repr(e))
            return jsonify(status="error", ok=False, reason="SERVER_ERROR"), 500

    # ========================================================
    # 2. DEVICE VERIFIES 6-DIGIT OTP + RETURNS DRIVER & TRIP
    # POST /api/device/auth/otp
    # ========================================================

    @bp.post("/api/device/auth/otp")
    def device_auth_otp():
        data = request.get_json(silent=True) or {}
        device_id = str(data.get("device_id", "")).strip()
        rfid_uid = str(data.get("rfid_uid", "")).strip().upper()
        compact_rfid = _compact_uid(rfid_uid)
        otp = str(data.get("otp", "")).strip()

        if not device_id or not compact_rfid or not otp:
            return jsonify(status="error", granted=False, reason="MISSING_FIELDS"), 400

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_otp_tables(cur)

                    cur.execute(
                        "SELECT id, vehicle_code, device_id, status FROM vehicles WHERE device_id = %s",
                        (device_id,),
                    )
                    vehicle = cur.fetchone()
                    if vehicle is None:
                        return jsonify(status="ok", granted=False, reason="VEHICLE_NOT_FOUND"), 200

                    cur.execute(
                        "SELECT locked_until FROM rfid_lockouts WHERE rfid_compact = %s",
                        (compact_rfid,),
                    )
                    lock_row = cur.fetchone()
                    if lock_row and lock_row["locked_until"] > datetime.now(timezone.utc):
                        return jsonify(status="ok", granted=False, reason="CARD_LOCKED_15M"), 200

                    cur.execute(
                        """
                        SELECT
                            r.id AS rfid_id,
                            r.status AS rfid_status,
                            dp.id AS driver_id,
                            dp.driver_code,
                            u.full_name,
                            u.role,
                            u.status AS user_status
                        FROM rfid_cards r
                        JOIN driver_profiles dp ON dp.id = r.driver_id
                        JOIN users u ON u.id = dp.user_id
                        WHERE REPLACE(REPLACE(REPLACE(UPPER(r.uid), ' ', ''), ':', ''), '-', '') = %s
                        """,
                        (compact_rfid,),
                    )
                    driver = cur.fetchone()
                    if driver is None:
                        return jsonify(status="ok", granted=False, reason="RFID_NOT_FOUND"), 200

                    cur.execute(
                        """
                        SELECT id, otp_hash, expires_at, attempts, max_attempts
                        FROM otp_requests
                        WHERE driver_id = %s
                          AND vehicle_id = %s
                          AND status = 'PENDING'
                        ORDER BY id DESC
                        LIMIT 1
                        FOR UPDATE
                        """,
                        (driver["driver_id"], vehicle["id"]),
                    )
                    otp_row = cur.fetchone()
                    if otp_row is None:
                        write_access_log(cur, driver["driver_id"], vehicle["id"], None, rfid_uid, "VEHICLE_AUTH", False, "OTP_NOT_FOUND")
                        conn.commit()
                        return jsonify(status="ok", granted=False, reason="OTP_NOT_FOUND"), 200

                    if otp_row["expires_at"] < datetime.now(timezone.utc):
                        cur.execute("UPDATE otp_requests SET status = 'EXPIRED' WHERE id = %s", (otp_row["id"],))
                        write_access_log(cur, driver["driver_id"], vehicle["id"], None, rfid_uid, "VEHICLE_AUTH", False, "OTP_EXPIRED")
                        conn.commit()
                        return jsonify(status="ok", granted=False, reason="OTP_EXPIRED"), 200

                    if not check_password_hash(otp_row["otp_hash"], otp):
                        next_attempts = int(otp_row["attempts"] or 0) + 1
                        max_att = int(otp_row["max_attempts"] or MAX_OTP_ATTEMPTS)
                        if next_attempts >= max_att:
                            cur.execute(
                                "UPDATE otp_requests SET attempts = %s, status = 'LOCKED' WHERE id = %s",
                                (next_attempts, otp_row["id"]),
                            )
                            locked_until = datetime.now(timezone.utc) + timedelta(minutes=CARD_LOCKOUT_MINUTES)
                            cur.execute(
                                """
                                INSERT INTO rfid_lockouts (rfid_compact, locked_until, reason, updated_at)
                                VALUES (%s, %s, '3_WRONG_OTP', NOW())
                                ON CONFLICT (rfid_compact)
                                DO UPDATE SET locked_until = EXCLUDED.locked_until, reason = EXCLUDED.reason, updated_at = NOW()
                                """,
                                (compact_rfid, locked_until),
                            )
                            write_access_log(cur, driver["driver_id"], vehicle["id"], None, rfid_uid, "VEHICLE_AUTH", False, "CARD_LOCKED_15M")
                            conn.commit()
                            _clear_live_otp_preview(driver["driver_code"])
                            return jsonify(status="ok", granted=False, reason="CARD_LOCKED_15M"), 200

                        cur.execute(
                            "UPDATE otp_requests SET attempts = %s WHERE id = %s",
                            (next_attempts, otp_row["id"]),
                        )
                        write_access_log(cur, driver["driver_id"], vehicle["id"], None, rfid_uid, "VEHICLE_AUTH", False, f"INVALID_OTP_{next_attempts}/{max_att}")
                        conn.commit()
                        return jsonify(status="ok", granted=False, reason="INVALID_OTP"), 200

                    cur.execute("UPDATE otp_requests SET status = 'USED' WHERE id = %s", (otp_row["id"],))
                    cur.execute("DELETE FROM rfid_lockouts WHERE rfid_compact = %s", (compact_rfid,))

                    cur.execute(
                        """
                        SELECT id, trip_code, status, origin_name, destination_name
                        FROM trips
                        WHERE driver_id = %s
                          AND vehicle_id = %s
                          AND status IN ('IN_PROGRESS', 'ASSIGNED', 'READY')
                        ORDER BY CASE status WHEN 'IN_PROGRESS' THEN 1 WHEN 'ASSIGNED' THEN 2 WHEN 'READY' THEN 3 ELSE 4 END, id ASC
                        LIMIT 1
                        """,
                        (driver["driver_id"], vehicle["id"]),
                    )
                    trip = cur.fetchone()

                    write_access_log(
                        cur,
                        driver["driver_id"],
                        vehicle["id"],
                        trip["id"] if trip else None,
                        rfid_uid,
                        "VEHICLE_AUTH",
                        True,
                        "OTP_GRANTED",
                    )
                    conn.commit()

            _clear_live_otp_preview(driver["driver_code"])
            return jsonify(
                status="ok",
                granted=True,
                reason="OK",
                driver={
                    "id": driver["driver_id"],
                    "driver_code": driver["driver_code"],
                    "full_name": driver["full_name"],
                },
                vehicle={
                    "id": vehicle["id"],
                    "vehicle_code": vehicle["vehicle_code"],
                    "device_id": vehicle["device_id"],
                    "status": vehicle["status"],
                },
                trip={
                    "id": trip["id"],
                    "trip_code": trip["trip_code"],
                    "status": trip["status"],
                    "origin_name": trip["origin_name"],
                    "destination_name": trip["destination_name"],
                } if trip else None,
            ), 200
        except Exception as e:
            print("[DEVICE AUTH OTP ERROR]", repr(e))
            return jsonify(status="error", granted=False, reason="SERVER_ERROR"), 500

    # ========================================================
    # 3. ADMIN & DRIVER CONTACT / OTP LOGS / UNLOCK APIs
    # ========================================================

    @bp.put("/api/admin/drivers/<int:driver_id>/contact")
    @admin_api_required
    def admin_update_driver_contact(driver_id):
        data = request.get_json(silent=True) or {}
        phone = str(data.get("phone", "")).strip()
        fcm_token = data.get("fcm_token")
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_otp_tables(cur)
                    cur.execute(
                        """
                        INSERT INTO driver_contact_devices (driver_id, phone, fcm_token, updated_at)
                        VALUES (%s, %s, %s, NOW())
                        ON CONFLICT (driver_id)
                        DO UPDATE SET
                            phone = COALESCE(NULLIF(%s, ''), driver_contact_devices.phone),
                            fcm_token = COALESCE(%s, driver_contact_devices.fcm_token),
                            updated_at = NOW()
                        """,
                        (driver_id, phone or None, fcm_token, phone, fcm_token),
                    )
                    conn.commit()
            return jsonify(status="ok", saved=True, driver_id=driver_id), 200
        except Exception as e:
            print("[ADMIN DRIVER CONTACT ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.get("/api/admin/otp-logs")
    @admin_api_required
    def admin_otp_logs():
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_otp_tables(cur)
                    cur.execute(
                        """
                        SELECT
                            o.id,
                            o.rfid_uid,
                            o.attempts,
                            o.max_attempts,
                            o.status,
                            o.delivery_channel,
                            o.created_at,
                            o.expires_at,
                            dp.driver_code,
                            u.full_name AS driver_name,
                            v.vehicle_code,
                            v.device_id
                        FROM otp_requests o
                        LEFT JOIN driver_profiles dp ON dp.id = o.driver_id
                        LEFT JOIN users u ON u.id = dp.user_id
                        LEFT JOIN vehicles v ON v.id = o.vehicle_id
                        ORDER BY o.id DESC
                        LIMIT 50
                        """
                    )
                    rows = cur.fetchall()

                    cur.execute(
                        """
                        SELECT rfid_compact, locked_until, reason, updated_at
                        FROM rfid_lockouts
                        WHERE locked_until > NOW()
                        ORDER BY locked_until DESC
                        """
                    )
                    locks = cur.fetchall()

            cache = _read_live_otp_cache()
            now_iso = datetime.now(timezone.utc).isoformat()
            live_otps = [
                v for v in cache.values()
                if isinstance(v, dict) and str(v.get("expires_at", "")) > now_iso
            ]

            return jsonify(
                status="ok",
                logs=[
                    {
                        "id": r["id"],
                        "rfid_uid": r["rfid_uid"],
                        "attempts": r["attempts"],
                        "max_attempts": r["max_attempts"],
                        "status": r["status"],
                        "delivery_channel": r["delivery_channel"],
                        "driver_code": r["driver_code"],
                        "driver_name": r["driver_name"],
                        "vehicle_code": r["vehicle_code"],
                        "device_id": r["device_id"],
                        "created_at": r["created_at"].isoformat() if r["created_at"] else None,
                        "expires_at": r["expires_at"].isoformat() if r["expires_at"] else None,
                    }
                    for r in rows
                ],
                lockouts=[
                    {
                        "rfid_compact": lk["rfid_compact"],
                        "locked_until": lk["locked_until"].isoformat() if lk["locked_until"] else None,
                        "reason": lk["reason"],
                    }
                    for lk in locks
                ],
                live_otps=live_otps,
                firebase_status=_get_firebase_status(),
            ), 200
        except Exception as e:
            print("[ADMIN OTP LOGS ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.post("/api/admin/fcm/test")
    @admin_api_required
    def admin_test_fcm():
        data = request.get_json(silent=True) or {}
        fcm_token = str(data.get("fcm_token", "")).strip()
        driver_id = data.get("driver_id")

        try:
            if not fcm_token and driver_id is not None:
                with get_db_connection() as conn:
                    with conn.cursor() as cur:
                        _ensure_otp_tables(cur)
                        cur.execute(
                            "SELECT fcm_token FROM driver_contact_devices WHERE driver_id = %s",
                            (int(driver_id),),
                        )
                        row = cur.fetchone()
                        fcm_token = str((row or {}).get("fcm_token") or "").strip()

            sent, info = _send_fcm_push(fcm_token, "123456", "TEST_VEHICLE")
            return jsonify(
                status="ok",
                sent=sent,
                detail=info,
                firebase_status=_get_firebase_status(),
            ), 200
        except Exception as e:
            print("[ADMIN FCM TEST ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.delete("/api/admin/rfid-lockouts/<rfid_compact>")
    @admin_api_required
    def admin_unlock_rfid(rfid_compact):
        compact = _compact_uid(rfid_compact)
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_otp_tables(cur)
                    cur.execute("DELETE FROM rfid_lockouts WHERE rfid_compact = %s", (compact,))
                    conn.commit()
            return jsonify(status="ok", unlocked=True, rfid_compact=compact), 200
        except Exception as e:
            print("[ADMIN UNLOCK RFID ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.put("/api/me/fcm-token")
    def driver_update_fcm_token():
        data = request.get_json(silent=True) or {}
        driver_code = str(data.get("driver_code", "")).strip().upper()
        fcm_token = str(data.get("fcm_token", "")).strip()
        phone = str(data.get("phone", "")).strip()
        if not driver_code or not fcm_token:
            return jsonify(status="error", reason="MISSING_FIELDS"), 400
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_otp_tables(cur)
                    cur.execute("SELECT id FROM driver_profiles WHERE driver_code = %s LIMIT 1", (driver_code,))
                    drv = cur.fetchone()
                    if drv is None:
                        return jsonify(status="error", reason="DRIVER_NOT_FOUND"), 404
                    cur.execute(
                        """
                        INSERT INTO driver_contact_devices (driver_id, phone, fcm_token, updated_at)
                        VALUES (%s, %s, %s, NOW())
                        ON CONFLICT (driver_id)
                        DO UPDATE SET
                            fcm_token = EXCLUDED.fcm_token,
                            phone = COALESCE(NULLIF(%s, ''), driver_contact_devices.phone),
                            updated_at = NOW()
                        """,
                        (drv["id"], phone or None, fcm_token, phone),
                    )
                    conn.commit()
            return jsonify(status="ok", updated=True, driver_code=driver_code), 200
        except Exception as e:
            print("[DRIVER FCM TOKEN ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.get("/api/driver/otp/active")
    def driver_active_otp():
        driver_code = str(request.args.get("driver_code", "")).strip().upper()
        if not driver_code:
            return jsonify(status="error", reason="MISSING_DRIVER_CODE"), 400
        cache = _read_live_otp_cache()
        item = cache.get(driver_code)
        now_iso = datetime.now(timezone.utc).isoformat()
        if not isinstance(item, dict) or str(item.get("expires_at", "")) <= now_iso:
            return jsonify(status="ok", found=False), 200
        return jsonify(status="ok", found=True, **item), 200

    return bp
