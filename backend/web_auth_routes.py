import os
import re
import secrets
import smtplib
from datetime import datetime, timedelta, timezone
from email.message import EmailMessage

from flask import Blueprint, jsonify, request, session
from werkzeug.security import check_password_hash, generate_password_hash

try:
    from driver_routes import (
        RESET_CODE_TTL_MINUTES,
        _check_rate_limit,
        _clear_login_fails,
        _password_error,
        _record_login_fail,
    )
except ImportError:
    from backend.driver_routes import (
        RESET_CODE_TTL_MINUTES,
        _check_rate_limit,
        _clear_login_fails,
        _password_error,
        _record_login_fail,
    )


_FORGOT_LAST = {}
FORGOT_COOLDOWN_SEC = 30


def _ensure_admin_reset_table(cur):
    cur.execute(
        """
        CREATE TABLE IF NOT EXISTS admin_password_resets (
            id SERIAL PRIMARY KEY,
            user_id INTEGER NOT NULL,
            code_hash TEXT NOT NULL,
            expires_at TIMESTAMPTZ NOT NULL,
            used BOOLEAN NOT NULL DEFAULT FALSE,
            created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
        )
        """
    )


def _smtp_configured():
    return bool(os.environ.get("SMTP_HOST") and os.environ.get("SMTP_FROM"))


def _send_reset_email(to_email, code):
    host = os.environ.get("SMTP_HOST", "")
    port = int(os.environ.get("SMTP_PORT", "587") or 587)
    user = os.environ.get("SMTP_USER", "")
    password = os.environ.get("SMTP_PASSWORD", "")
    sender = os.environ.get("SMTP_FROM", "")

    msg = EmailMessage()
    msg["Subject"] = "SmartFleet - Mã đặt lại mật khẩu quản trị"
    msg["From"] = sender
    msg["To"] = to_email
    msg.set_content(
        f"Mã xác nhận đặt lại mật khẩu SmartFleet của bạn là: {code}\n"
        f"Mã có hiệu lực trong {RESET_CODE_TTL_MINUTES} phút. "
        "Nếu bạn không yêu cầu, hãy bỏ qua email này."
    )

    if port == 465:
        with smtplib.SMTP_SSL(host, port, timeout=15) as smtp:
            if user:
                smtp.login(user, password)
            smtp.send_message(msg)
    else:
        with smtplib.SMTP(host, port, timeout=15) as smtp:
            smtp.starttls()
            if user:
                smtp.login(user, password)
            smtp.send_message(msg)


def create_web_auth_blueprint(get_db_connection, admin_api_required):
    bp = Blueprint("smartfleet_web_auth", __name__)

    # --------------------------------------------------------
    # CHANGE PASSWORD (ADMIN ALREADY LOGGED IN)
    # --------------------------------------------------------

    @bp.post("/api/admin/password/change")
    @admin_api_required
    def admin_change_password():
        data = request.get_json(silent=True) or {}
        current_password = str(data.get("current_password", ""))
        new_password = str(data.get("new_password", ""))
        confirm_password = str(data.get("confirm_password", ""))
        user_id = session.get("admin_user_id")

        if not current_password:
            return jsonify(status="error", reason="MISSING_CURRENT", message="Vui lòng nhập mật khẩu hiện tại."), 400
        pw_error = _password_error(new_password, confirm_password)
        if pw_error:
            return jsonify(status="error", reason="INVALID_PASSWORD", message=pw_error), 400

        key = f"webchg:{user_id}"
        locked, retry_sec = _check_rate_limit(key)
        if locked:
            return jsonify(
                status="error",
                reason="TOO_MANY_ATTEMPTS",
                retry_after_sec=retry_sec,
                message="Nhập sai quá nhiều lần. Vui lòng thử lại sau.",
            ), 429

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute("SELECT password_hash FROM users WHERE id = %s", (user_id,))
                    row = cur.fetchone()
                    if row is None:
                        return jsonify(status="error", reason="USER_NOT_FOUND"), 404
                    if not check_password_hash(row["password_hash"] or "", current_password):
                        _record_login_fail(key)
                        return jsonify(
                            status="error",
                            reason="WRONG_CURRENT_PASSWORD",
                            message="Mật khẩu hiện tại không đúng.",
                        ), 400
                    if current_password == new_password:
                        return jsonify(
                            status="error",
                            reason="SAME_PASSWORD",
                            message="Mật khẩu mới phải khác mật khẩu hiện tại.",
                        ), 400
                    cur.execute(
                        "UPDATE users SET password_hash = %s WHERE id = %s",
                        (generate_password_hash(new_password), user_id),
                    )
                    conn.commit()
            _clear_login_fails(key)
            return jsonify(status="ok", changed=True, message="Đổi mật khẩu thành công."), 200
        except Exception as e:
            print("[ADMIN CHANGE PASSWORD ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    # --------------------------------------------------------
    # FORGOT / RESET PASSWORD (CODE SENT BY EMAIL)
    # --------------------------------------------------------

    @bp.post("/api/auth/forgot")
    def admin_forgot_password():
        data = request.get_json(silent=True) or {}
        email = str(data.get("email", "")).strip().lower()
        if not email or not re.fullmatch(r"[^@\s]+@[^@\s]+", email):
            return jsonify(status="error", reason="INVALID_EMAIL", message="Email không hợp lệ."), 400

        if not _smtp_configured():
            return jsonify(
                status="error",
                reason="EMAIL_NOT_CONFIGURED",
                message="Máy chủ chưa cấu hình gửi email. Liên hệ quản trị hệ thống.",
            ), 503

        now = datetime.now(timezone.utc)
        last = _FORGOT_LAST.get(email)
        if last is not None and (now - last).total_seconds() < FORGOT_COOLDOWN_SEC:
            return jsonify(
                status="error",
                reason="TOO_FREQUENT",
                message="Vui lòng đợi ít phút trước khi yêu cầu mã mới.",
            ), 429
        _FORGOT_LAST[email] = now

        # Phản hồi giống nhau dù email có tồn tại hay không (chống dò tài khoản).
        generic_ok = jsonify(
            status="ok",
            sent=True,
            expires_in_sec=RESET_CODE_TTL_MINUTES * 60,
            message="Nếu email thuộc tài khoản quản trị, mã xác nhận đã được gửi.",
        )

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_admin_reset_table(cur)
                    cur.execute(
                        "SELECT id, role, status FROM users WHERE LOWER(email) = %s LIMIT 1",
                        (email,),
                    )
                    user = cur.fetchone()
                    if user is None or user["role"] != "ADMIN" or user["status"] != "ACTIVE":
                        return generic_ok, 200

                    code = str(secrets.randbelow(900000) + 100000)
                    cur.execute(
                        "UPDATE admin_password_resets SET used = TRUE WHERE user_id = %s AND used = FALSE",
                        (user["id"],),
                    )
                    cur.execute(
                        """
                        INSERT INTO admin_password_resets (user_id, code_hash, expires_at)
                        VALUES (%s, %s, %s)
                        """,
                        (
                            user["id"],
                            generate_password_hash(code),
                            now + timedelta(minutes=RESET_CODE_TTL_MINUTES),
                        ),
                    )
                    conn.commit()

            try:
                _send_reset_email(email, code)
            except Exception as mail_err:
                print("[ADMIN FORGOT MAIL ERROR]", repr(mail_err))
                return jsonify(
                    status="error",
                    reason="EMAIL_SEND_FAILED",
                    message="Không gửi được email. Vui lòng thử lại sau.",
                ), 502
            return generic_ok, 200
        except Exception as e:
            print("[ADMIN FORGOT ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.post("/api/auth/reset")
    def admin_reset_password():
        data = request.get_json(silent=True) or {}
        email = str(data.get("email", "")).strip().lower()
        code = str(data.get("code", "")).strip()
        new_password = str(data.get("new_password", ""))
        confirm_password = str(data.get("confirm_password", ""))

        if not email or not re.fullmatch(r"\d{6}", code):
            return jsonify(status="error", reason="INVALID_INPUT", message="Cần nhập email và mã 6 số."), 400
        pw_error = _password_error(new_password, confirm_password)
        if pw_error:
            return jsonify(status="error", reason="INVALID_PASSWORD", message=pw_error), 400

        key = f"webreset:{email}"
        locked, retry_sec = _check_rate_limit(key)
        if locked:
            return jsonify(
                status="error",
                reason="TOO_MANY_ATTEMPTS",
                retry_after_sec=retry_sec,
                message="Nhập sai mã quá nhiều lần. Vui lòng thử lại sau.",
            ), 429

        invalid = jsonify(status="error", reason="RESET_CODE_INVALID", message="Mã xác nhận không đúng hoặc đã hết hạn.")

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_admin_reset_table(cur)
                    cur.execute(
                        "SELECT id, role, status FROM users WHERE LOWER(email) = %s LIMIT 1",
                        (email,),
                    )
                    user = cur.fetchone()
                    if user is None or user["role"] != "ADMIN" or user["status"] != "ACTIVE":
                        _record_login_fail(key)
                        return invalid, 400

                    cur.execute(
                        """
                        SELECT id, code_hash, expires_at
                        FROM admin_password_resets
                        WHERE user_id = %s AND used = FALSE
                        ORDER BY id DESC
                        LIMIT 1
                        """,
                        (user["id"],),
                    )
                    reset_row = cur.fetchone()
                    if (
                        reset_row is None
                        or reset_row["expires_at"] <= datetime.now(timezone.utc)
                        or not check_password_hash(reset_row["code_hash"], code)
                    ):
                        _record_login_fail(key)
                        return invalid, 400

                    cur.execute(
                        "UPDATE users SET password_hash = %s WHERE id = %s",
                        (generate_password_hash(new_password), user["id"]),
                    )
                    cur.execute("UPDATE admin_password_resets SET used = TRUE WHERE id = %s", (reset_row["id"],))
                    conn.commit()
            _clear_login_fails(key)
            return jsonify(status="ok", reset=True, message="Đặt lại mật khẩu thành công."), 200
        except Exception as e:
            print("[ADMIN RESET ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    return bp
