import math
import os
import re
from datetime import datetime, timezone

import psycopg
from flask import Blueprint, jsonify, render_template, request, session
from werkzeug.security import generate_password_hash


def _haversine_km(lat1, lon1, lat2, lon2):
    r_km = 6371.0
    d_lat = math.radians(lat2 - lat1)
    d_lon = math.radians(lon2 - lon1)
    a = (
        math.sin(d_lat / 2.0) ** 2
        + math.cos(math.radians(lat1))
        * math.cos(math.radians(lat2))
        * math.sin(d_lon / 2.0) ** 2
    )
    return 2.0 * r_km * math.atan2(math.sqrt(a), math.sqrt(max(0.0, 1.0 - a)))


def _normalize_rfid_uid(raw_uid):
    cleaned = re.sub(r"[^0-9A-Za-z]", "", str(raw_uid or "")).upper()
    if not cleaned:
        return ""
    if len(cleaned) % 2 == 0 and len(cleaned) >= 8:
        return " ".join(cleaned[i:i + 2] for i in range(0, len(cleaned), 2))
    return re.sub(r"\s+", " ", str(raw_uid or "").strip().upper())


def _compact_rfid_uid(raw_uid):
    return re.sub(r"[^0-9A-Za-z]", "", str(raw_uid or "")).upper()


def _ensure_audit_table(cur):
    cur.execute(
        """
        CREATE TABLE IF NOT EXISTS audit_logs (
            id SERIAL PRIMARY KEY,
            admin_email TEXT,
            action TEXT NOT NULL,
            entity_type TEXT NOT NULL,
            entity_id TEXT,
            detail TEXT,
            created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
        )
        """
    )


def _write_audit(cur, action, entity_type, entity_id, detail):
    _ensure_audit_table(cur)
    admin_email = (
        session.get("admin_email")
        or session.get("email")
        or "admin"
    )
    cur.execute(
        """
        INSERT INTO audit_logs (admin_email, action, entity_type, entity_id, detail)
        VALUES (%s, %s, %s, %s, %s)
        """,
        (
            str(admin_email)[:120],
            str(action)[:40],
            str(entity_type)[:40],
            str(entity_id)[:64] if entity_id is not None else None,
            str(detail)[:300] if detail is not None else None,
        ),
    )


def _parse_iso(ts_str):
    if not ts_str:
        return None
    try:
        return datetime.fromisoformat(str(ts_str).replace("Z", "+00:00"))
    except ValueError:
        return None


def _compute_route_km(points):
    total = 0.0
    for i in range(1, len(points)):
        p1 = points[i - 1]
        p2 = points[i]
        d = _haversine_km(p1[0], p1[1], p2[0], p2[1])
        if d <= 2.0:
            total += d
    return total


def create_admin_blueprint(
    get_db_connection,
    admin_login_required,
    admin_api_required,
    camera_history_dir,
    read_json_safe,
):
    bp = Blueprint("smartfleet_admin", __name__)

    # ========================================================
    # PAGE ROUTES
    # ========================================================

    @bp.get("/admin/manage")
    @admin_login_required
    def manage_page():
        return render_template("manage.html")

    @bp.get("/playback")
    @admin_login_required
    def playback_page():
        return render_template("playback.html")

    @bp.get("/reports")
    @admin_login_required
    def reports_page():
        return render_template("reports.html")

    # ========================================================
    # DRIVERS CRUD
    # ========================================================

    @bp.get("/api/admin/drivers")
    @admin_api_required
    def admin_list_drivers():
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        SELECT
                            dp.id,
                            dp.driver_code,
                            u.id AS user_id,
                            u.full_name,
                            u.email,
                            u.status,
                            (p.pin_hash IS NOT NULL AND p.pin_hash <> '') AS has_pin,
                            STRING_AGG(r.uid, ', ' ORDER BY r.id) AS rfid_uids
                        FROM driver_profiles dp
                        JOIN users u ON u.id = dp.user_id
                        LEFT JOIN driver_pins p ON p.driver_id = dp.id
                        LEFT JOIN rfid_cards r ON r.driver_id = dp.id
                        GROUP BY dp.id, dp.driver_code, u.id, u.full_name, u.email, u.status, p.pin_hash
                        ORDER BY dp.id ASC
                        """
                    )
                    rows = cur.fetchall()
            return jsonify(status="ok", count=len(rows), drivers=rows), 200
        except Exception as e:
            print("[ADMIN LIST DRIVERS ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.post("/api/admin/drivers")
    @admin_api_required
    def admin_create_driver():
        data = request.get_json(silent=True) or {}
        full_name = str(data.get("full_name", "")).strip()
        driver_code = str(data.get("driver_code", "")).strip().upper()
        email = str(data.get("email", "")).strip().lower()
        pin = str(data.get("pin", "")).strip()
        status = str(data.get("status", "ACTIVE")).strip().upper()

        if status not in ("ACTIVE", "LOCKED", "DISABLED"):
            status = "ACTIVE"

        if not full_name or not driver_code:
            return jsonify(status="error", reason="MISSING_FIELDS", message="Cần nhập họ tên và mã tài xế"), 400

        if not email:
            safe_slug = re.sub(r"[^a-z0-9]", "", driver_code.lower()) or "driver"
            email = f"{safe_slug}@smartfleet.local"

        if pin and (not pin.isdigit() or len(pin) < 4 or len(pin) > 8):
            return jsonify(status="error", reason="INVALID_PIN", message="PIN phải gồm 4-8 chữ số"), 400

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    pw_hash = generate_password_hash(pin or "123456")
                    cur.execute(
                        """
                        INSERT INTO users (full_name, email, password_hash, role, status)
                        VALUES (%s, %s, %s, 'DRIVER', %s)
                        RETURNING id
                        """,
                        (full_name, email, pw_hash, status),
                    )
                    user_id = cur.fetchone()["id"]

                    cur.execute(
                        """
                        INSERT INTO driver_profiles (user_id, driver_code)
                        VALUES (%s, %s)
                        RETURNING id
                        """,
                        (user_id, driver_code),
                    )
                    driver_id = cur.fetchone()["id"]

                    if pin:
                        cur.execute(
                            """
                            INSERT INTO driver_pins (driver_id, pin_hash)
                            VALUES (%s, %s)
                            """,
                            (driver_id, generate_password_hash(pin)),
                        )

                    _write_audit(
                        cur,
                        "CREATE",
                        "DRIVER",
                        driver_id,
                        f"{driver_code} - {full_name} ({status})",
                    )
                    conn.commit()
            return jsonify(status="ok", created=True, driver_id=driver_id), 201
        except psycopg.errors.UniqueViolation:
            return jsonify(status="error", reason="DUPLICATE_DRIVER", message="Mã tài xế hoặc email đã tồn tại"), 409
        except Exception as e:
            print("[ADMIN CREATE DRIVER ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.put("/api/admin/drivers/<int:driver_id>")
    @admin_api_required
    def admin_update_driver(driver_id):
        data = request.get_json(silent=True) or {}
        full_name = str(data.get("full_name", "")).strip()
        driver_code = str(data.get("driver_code", "")).strip().upper()
        status = str(data.get("status", "")).strip().upper()
        pin = str(data.get("pin", "")).strip()

        if pin and (not pin.isdigit() or len(pin) < 4 or len(pin) > 8):
            return jsonify(status="error", reason="INVALID_PIN", message="PIN phải gồm 4-8 chữ số"), 400

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        SELECT dp.id, dp.user_id, dp.driver_code, u.full_name, u.status
                        FROM driver_profiles dp
                        JOIN users u ON u.id = dp.user_id
                        WHERE dp.id = %s
                        """,
                        (driver_id,),
                    )
                    existing = cur.fetchone()
                    if existing is None:
                        return jsonify(status="error", reason="DRIVER_NOT_FOUND"), 404

                    new_name = full_name or existing["full_name"]
                    new_code = driver_code or existing["driver_code"]
                    new_status = status if status in ("ACTIVE", "LOCKED", "DISABLED") else existing["status"]

                    cur.execute(
                        """
                        UPDATE users
                        SET full_name = %s, status = %s
                        WHERE id = %s
                        """,
                        (new_name, new_status, existing["user_id"]),
                    )
                    cur.execute(
                        """
                        UPDATE driver_profiles
                        SET driver_code = %s
                        WHERE id = %s
                        """,
                        (new_code, driver_id),
                    )

                    if pin:
                        pin_hash = generate_password_hash(pin)
                        cur.execute(
                            """
                            UPDATE driver_pins
                            SET pin_hash = %s
                            WHERE driver_id = %s
                            """,
                            (pin_hash, driver_id),
                        )
                        if cur.rowcount == 0:
                            cur.execute(
                                """
                                INSERT INTO driver_pins (driver_id, pin_hash)
                                VALUES (%s, %s)
                                """,
                                (driver_id, pin_hash),
                            )

                    _write_audit(
                        cur,
                        "UPDATE",
                        "DRIVER",
                        driver_id,
                        f"{new_code} - {new_name} ({new_status})" + (" [PIN updated]" if pin else ""),
                    )
                    conn.commit()
            return jsonify(status="ok", updated=True, driver_id=driver_id), 200
        except psycopg.errors.UniqueViolation:
            return jsonify(status="error", reason="DUPLICATE_DRIVER_CODE"), 409
        except Exception as e:
            print("[ADMIN UPDATE DRIVER ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    # ========================================================
    # RFID CARDS CRUD
    # ========================================================

    @bp.get("/api/admin/rfid-cards")
    @admin_api_required
    def admin_list_rfid_cards():
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        SELECT
                            r.id,
                            r.uid,
                            r.status,
                            r.driver_id,
                            dp.driver_code,
                            u.full_name AS driver_name
                        FROM rfid_cards r
                        LEFT JOIN driver_profiles dp ON dp.id = r.driver_id
                        LEFT JOIN users u ON u.id = dp.user_id
                        ORDER BY r.id ASC
                        """
                    )
                    rows = cur.fetchall()
            return jsonify(status="ok", count=len(rows), cards=rows), 200
        except Exception as e:
            print("[ADMIN LIST RFID ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.post("/api/admin/rfid-cards")
    @admin_api_required
    def admin_create_rfid_card():
        data = request.get_json(silent=True) or {}
        uid = _normalize_rfid_uid(data.get("uid", ""))
        driver_id = data.get("driver_id")
        status = str(data.get("status", "ACTIVE")).strip().upper()
        if status not in ("ACTIVE", "LOCKED", "REVOKED"):
            status = "ACTIVE"

        if not uid:
            return jsonify(status="error", reason="MISSING_UID", message="Cần nhập UID thẻ RFID"), 400

        driver_id_val = int(driver_id) if driver_id not in (None, "", "null") else None

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        SELECT id
                        FROM rfid_cards
                        WHERE REPLACE(REPLACE(REPLACE(UPPER(uid), ' ', ''), ':', ''), '-', '') = %s
                        LIMIT 1
                        """,
                        (_compact_rfid_uid(uid),),
                    )
                    if cur.fetchone():
                        return jsonify(status="error", reason="DUPLICATE_UID", message="UID thẻ RFID đã tồn tại"), 409

                    cur.execute(
                        """
                        INSERT INTO rfid_cards (uid, driver_id, status)
                        VALUES (%s, %s, %s)
                        RETURNING id
                        """,
                        (uid, driver_id_val, status),
                    )
                    card_id = cur.fetchone()["id"]
                    _write_audit(
                        cur,
                        "CREATE",
                        "RFID",
                        card_id,
                        f"UID={uid}, driver_id={driver_id_val}, status={status}",
                    )
                    conn.commit()
            return jsonify(status="ok", created=True, card_id=card_id, uid=uid), 201
        except Exception as e:
            print("[ADMIN CREATE RFID ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.put("/api/admin/rfid-cards/<int:card_id>")
    @admin_api_required
    def admin_update_rfid_card(card_id):
        data = request.get_json(silent=True) or {}
        uid_raw = data.get("uid")
        status_raw = data.get("status")
        has_driver_key = "driver_id" in data
        driver_id = data.get("driver_id")

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute("SELECT id, uid, driver_id, status FROM rfid_cards WHERE id = %s", (card_id,))
                    existing = cur.fetchone()
                    if existing is None:
                        return jsonify(status="error", reason="CARD_NOT_FOUND"), 404

                    new_uid = _normalize_rfid_uid(uid_raw) if uid_raw else existing["uid"]
                    new_status = str(status_raw).strip().upper() if status_raw else existing["status"]
                    if new_status not in ("ACTIVE", "LOCKED", "REVOKED"):
                        new_status = existing["status"]

                    if has_driver_key:
                        new_driver_id = int(driver_id) if driver_id not in (None, "", "null") else None
                    else:
                        new_driver_id = existing["driver_id"]

                    cur.execute(
                        """
                        UPDATE rfid_cards
                        SET uid = %s, driver_id = %s, status = %s
                        WHERE id = %s
                        """,
                        (new_uid, new_driver_id, new_status, card_id),
                    )
                    _write_audit(
                        cur,
                        "UPDATE",
                        "RFID",
                        card_id,
                        f"UID={new_uid}, driver_id={new_driver_id}, status={new_status}",
                    )
                    conn.commit()
            return jsonify(status="ok", updated=True, card_id=card_id), 200
        except psycopg.errors.UniqueViolation:
            return jsonify(status="error", reason="DUPLICATE_UID"), 409
        except Exception as e:
            print("[ADMIN UPDATE RFID ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.delete("/api/admin/rfid-cards/<int:card_id>")
    @admin_api_required
    def admin_delete_rfid_card(card_id):
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute("DELETE FROM rfid_cards WHERE id = %s RETURNING uid", (card_id,))
                    deleted = cur.fetchone()
                    if deleted is None:
                        return jsonify(status="error", reason="CARD_NOT_FOUND"), 404
                    _write_audit(cur, "DELETE", "RFID", card_id, f"Deleted UID={deleted['uid']}")
                    conn.commit()
            return jsonify(status="ok", deleted=True, card_id=card_id), 200
        except Exception as e:
            print("[ADMIN DELETE RFID ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    # ========================================================
    # VEHICLES CRUD
    # ========================================================

    @bp.post("/api/admin/vehicles")
    @admin_api_required
    def admin_create_vehicle():
        data = request.get_json(silent=True) or {}
        vehicle_code = str(data.get("vehicle_code", "")).strip().upper()
        device_id = str(data.get("device_id", "")).strip().upper()
        status = str(data.get("status", "AVAILABLE")).strip().upper()
        if status not in ("AVAILABLE", "IN_TRIP", "DISABLED", "MAINTENANCE"):
            status = "AVAILABLE"

        if not vehicle_code or not device_id:
            return jsonify(status="error", reason="MISSING_FIELDS", message="Cần nhập mã xe và Device ID"), 400

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        INSERT INTO vehicles (vehicle_code, device_id, status)
                        VALUES (%s, %s, %s)
                        RETURNING id
                        """,
                        (vehicle_code, device_id, status),
                    )
                    veh_id = cur.fetchone()["id"]
                    _write_audit(cur, "CREATE", "VEHICLE", veh_id, f"{vehicle_code} ({device_id}) -> {status}")
                    conn.commit()
            return jsonify(status="ok", created=True, vehicle_id=veh_id), 201
        except psycopg.errors.UniqueViolation:
            return jsonify(status="error", reason="DUPLICATE_VEHICLE", message="Mã xe hoặc Device ID đã tồn tại"), 409
        except Exception as e:
            print("[ADMIN CREATE VEHICLE ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.put("/api/admin/vehicles/<int:vehicle_id>")
    @admin_api_required
    def admin_update_vehicle(vehicle_id):
        data = request.get_json(silent=True) or {}
        vehicle_code = str(data.get("vehicle_code", "")).strip().upper()
        device_id = str(data.get("device_id", "")).strip().upper()
        status = str(data.get("status", "")).strip().upper()

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute("SELECT id, vehicle_code, device_id, status FROM vehicles WHERE id = %s", (vehicle_id,))
                    existing = cur.fetchone()
                    if existing is None:
                        return jsonify(status="error", reason="VEHICLE_NOT_FOUND"), 404

                    new_code = vehicle_code or existing["vehicle_code"]
                    new_dev = device_id or existing["device_id"]
                    new_status = (
                        status
                        if status in ("AVAILABLE", "IN_TRIP", "DISABLED", "MAINTENANCE")
                        else existing["status"]
                    )

                    cur.execute(
                        """
                        UPDATE vehicles
                        SET vehicle_code = %s, device_id = %s, status = %s
                        WHERE id = %s
                        """,
                        (new_code, new_dev, new_status, vehicle_id),
                    )
                    _write_audit(cur, "UPDATE", "VEHICLE", vehicle_id, f"{new_code} ({new_dev}) -> {new_status}")
                    conn.commit()
            return jsonify(status="ok", updated=True, vehicle_id=vehicle_id), 200
        except psycopg.errors.UniqueViolation:
            return jsonify(status="error", reason="DUPLICATE_VEHICLE"), 409
        except Exception as e:
            print("[ADMIN UPDATE VEHICLE ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    # ========================================================
    # TRIPS / ASSIGNMENTS CRUD
    # ========================================================

    @bp.post("/api/admin/trips")
    @admin_api_required
    def admin_create_trip():
        data = request.get_json(silent=True) or {}
        trip_code = str(data.get("trip_code", "")).strip().upper()
        origin_name = str(data.get("origin_name", "")).strip()
        destination_name = str(data.get("destination_name", "")).strip()

        try:
            vehicle_id = int(data.get("vehicle_id"))
            driver_id = int(data.get("driver_id"))
        except (TypeError, ValueError):
            return jsonify(status="error", reason="INVALID_IDS", message="Cần chọn phương tiện và tài xế"), 400

        if not trip_code or not origin_name or not destination_name:
            return jsonify(status="error", reason="MISSING_FIELDS", message="Cần nhập đủ mã chuyến, điểm đi và điểm đến"), 400

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        INSERT INTO trips (trip_code, vehicle_id, driver_id, origin_name, destination_name, status)
                        VALUES (%s, %s, %s, %s, %s, 'ASSIGNED')
                        RETURNING id
                        """,
                        (trip_code, vehicle_id, driver_id, origin_name, destination_name),
                    )
                    trip_id = cur.fetchone()["id"]
                    _write_audit(
                        cur,
                        "CREATE",
                        "TRIP",
                        trip_id,
                        f"{trip_code}: veh={vehicle_id}, drv={driver_id} ({origin_name} -> {destination_name})",
                    )
                    conn.commit()
            return jsonify(status="ok", created=True, trip_id=trip_id), 201
        except psycopg.errors.UniqueViolation:
            return jsonify(status="error", reason="DUPLICATE_TRIP_CODE", message="Mã chuyến đã tồn tại"), 409
        except Exception as e:
            print("[ADMIN CREATE TRIP ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.post("/api/admin/trips/<int:trip_id>/cancel")
    @admin_api_required
    def admin_cancel_trip(trip_id):
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute("SELECT id, trip_code, vehicle_id, status FROM trips WHERE id = %s FOR UPDATE", (trip_id,))
                    trip = cur.fetchone()
                    if trip is None:
                        return jsonify(status="error", reason="TRIP_NOT_FOUND"), 404

                    cur.execute(
                        "UPDATE trips SET status = 'CANCELLED' WHERE id = %s",
                        (trip_id,),
                    )

                    cur.execute(
                        "SELECT 1 FROM trips WHERE vehicle_id = %s AND status = 'IN_PROGRESS' LIMIT 1",
                        (trip["vehicle_id"],),
                    )
                    if cur.fetchone() is None:
                        cur.execute(
                            "UPDATE vehicles SET status = 'AVAILABLE' WHERE id = %s AND status = 'IN_TRIP'",
                            (trip["vehicle_id"],),
                        )

                    _write_audit(cur, "CANCEL", "TRIP", trip_id, f"Cancelled {trip['trip_code']}")
                    conn.commit()
            return jsonify(status="ok", cancelled=True, trip_id=trip_id), 200
        except Exception as e:
            print("[ADMIN CANCEL TRIP ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    # ========================================================
    # ROUTE PLAYBACK API
    # ========================================================

    @bp.get("/api/admin/track")
    @admin_api_required
    def admin_track_playback():
        vehicle_id_raw = request.args.get("vehicle_id")
        trip_id_raw = request.args.get("trip_id")
        date_str = str(request.args.get("date", "")).strip()

        conditions = []
        params = []

        if vehicle_id_raw:
            try:
                conditions.append("g.vehicle_id = %s")
                params.append(int(vehicle_id_raw))
            except ValueError:
                return jsonify(status="error", reason="INVALID_VEHICLE_ID"), 400

        if trip_id_raw:
            try:
                conditions.append("g.trip_id = %s")
                params.append(int(trip_id_raw))
            except ValueError:
                return jsonify(status="error", reason="INVALID_TRIP_ID"), 400

        if date_str:
            try:
                datetime.strptime(date_str, "%Y-%m-%d")
                conditions.append("(g.recorded_at AT TIME ZONE 'Asia/Ho_Chi_Minh')::date = %s::date")
                params.append(date_str)
            except ValueError:
                return jsonify(status="error", reason="INVALID_DATE"), 400

        if not conditions:
            return jsonify(status="error", reason="FILTER_REQUIRED", message="Cần chọn xe hoặc chuyến đi"), 400

        where_sql = " AND ".join(conditions)

        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        f"""
                        SELECT
                            g.id,
                            g.trip_id,
                            g.vehicle_id,
                            g.latitude,
                            g.longitude,
                            g.speed_kmh,
                            g.satellites,
                            g.recorded_at
                        FROM gps_logs g
                        WHERE {where_sql}
                        ORDER BY g.recorded_at ASC, g.id ASC
                        LIMIT 5000
                        """,
                        tuple(params),
                    )
                    rows = cur.fetchall()

            points = []
            coords = []
            max_speed = 0.0
            sum_speed = 0.0

            for r in rows:
                lat = float(r["latitude"])
                lng = float(r["longitude"])
                spd = float(r["speed_kmh"] or 0.0)
                if spd > max_speed:
                    max_speed = spd
                sum_speed += spd
                coords.append((lat, lng))
                points.append({
                    "id": r["id"],
                    "trip_id": r["trip_id"],
                    "vehicle_id": r["vehicle_id"],
                    "latitude": lat,
                    "longitude": lng,
                    "speed_kmh": round(spd, 2),
                    "satellites": r["satellites"],
                    "recorded_at": r["recorded_at"].isoformat() if r["recorded_at"] else None,
                })

            total_km = _compute_route_km(coords)
            duration_min = 0.0
            if len(rows) >= 2 and rows[0]["recorded_at"] and rows[-1]["recorded_at"]:
                duration_min = max(0.0, (rows[-1]["recorded_at"] - rows[0]["recorded_at"]).total_seconds() / 60.0)

            avg_speed = (sum_speed / len(points)) if points else 0.0

            return jsonify(
                status="ok",
                count=len(points),
                points=points,
                summary={
                    "total_km": round(total_km, 2),
                    "duration_min": round(duration_min, 1),
                    "max_speed_kmh": round(max_speed, 1),
                    "avg_speed_kmh": round(avg_speed, 1),
                    "start_time": points[0]["recorded_at"] if points else None,
                    "end_time": points[-1]["recorded_at"] if points else None,
                },
            ), 200
        except Exception as e:
            print("[ADMIN TRACK PLAYBACK ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    # ========================================================
    # DROWSINESS ALERTS (WITH PHOTO + LOCATION), DRIVER REPORTS, AUDIT LOGS
    # ========================================================

    @bp.get("/api/admin/drowsiness-events")
    @admin_api_required
    def admin_drowsiness_events():
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        SELECT
                            al.id,
                            al.reason,
                            al.created_at,
                            al.driver_id,
                            dp.driver_code,
                            u.full_name AS driver_name,
                            al.vehicle_id,
                            v.vehicle_code,
                            v.device_id,
                            al.trip_id,
                            t.trip_code
                        FROM access_logs al
                        LEFT JOIN driver_profiles dp ON dp.id = al.driver_id
                        LEFT JOIN users u ON u.id = dp.user_id
                        LEFT JOIN vehicles v ON v.id = al.vehicle_id
                        LEFT JOIN trips t ON t.id = al.trip_id
                        WHERE al.event = 'DROWSINESS_ALERT'
                        ORDER BY al.created_at DESC
                        LIMIT 100
                        """
                    )
                    rows = cur.fetchall()

                    snap_cache = {}
                    events = []

                    for r in rows:
                        lat = None
                        lng = None
                        reason = r["reason"] or ""
                        m = re.search(r"([-+]?\d+(?:\.\d+)?)\s*,\s*([-+]?\d+(?:\.\d+)?)", reason)
                        if m:
                            try:
                                lat = float(m.group(1))
                                lng = float(m.group(2))
                            except ValueError:
                                lat = lng = None

                        if (lat is None or lng is None) and r["vehicle_id"] is not None and r["created_at"] is not None:
                            cur.execute(
                                """
                                SELECT latitude, longitude
                                FROM gps_logs
                                WHERE vehicle_id = %s
                                ORDER BY ABS(EXTRACT(EPOCH FROM (recorded_at - %s))) ASC
                                LIMIT 1
                                """,
                                (r["vehicle_id"], r["created_at"]),
                            )
                            gps_row = cur.fetchone()
                            if gps_row:
                                lat = float(gps_row["latitude"])
                                lng = float(gps_row["longitude"])

                        dev_id = r["device_id"]
                        image_url = None
                        perclos = None
                        if dev_id:
                            if dev_id not in snap_cache:
                                idx_path = os.path.join(camera_history_dir, dev_id, "index.json")
                                raw_snaps = read_json_safe(idx_path)
                                snap_cache[dev_id] = raw_snaps if isinstance(raw_snaps, list) else []

                            best_snap = None
                            best_diff = 120.0
                            evt_dt = r["created_at"]
                            for s in snap_cache[dev_id]:
                                if s.get("kind") != "DROWSINESS_ALERT":
                                    continue
                                s_dt = _parse_iso(s.get("captured_at"))
                                if evt_dt and s_dt:
                                    diff = abs((evt_dt - s_dt).total_seconds())
                                    if diff < best_diff:
                                        best_diff = diff
                                        best_snap = s
                            if best_snap:
                                image_url = best_snap.get("image_url")
                                perclos = best_snap.get("perclos")

                        events.append({
                            "id": r["id"],
                            "driver_code": r["driver_code"],
                            "driver_name": r["driver_name"],
                            "vehicle_code": r["vehicle_code"],
                            "device_id": dev_id,
                            "trip_id": r["trip_id"],
                            "trip_code": r["trip_code"],
                            "reason": reason,
                            "latitude": lat,
                            "longitude": lng,
                            "image_url": image_url,
                            "perclos": perclos,
                            "created_at": r["created_at"].isoformat() if r["created_at"] else None,
                        })

            return jsonify(status="ok", count=len(events), events=events), 200
        except Exception as e:
            print("[ADMIN DROWSINESS EVENTS ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.get("/api/admin/reports/drivers")
    @admin_api_required
    def admin_driver_reports():
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        SELECT
                            dp.id AS driver_id,
                            dp.driver_code,
                            u.full_name,
                            u.status,
                            COUNT(DISTINCT t.id) AS trip_count,
                            COALESCE(SUM(
                                CASE
                                    WHEN t.started_at IS NOT NULL THEN
                                        EXTRACT(EPOCH FROM (COALESCE(t.completed_at, NOW()) - t.started_at)) / 3600.0
                                    ELSE 0
                                END
                            ), 0) AS driving_hours
                        FROM driver_profiles dp
                        JOIN users u ON u.id = dp.user_id
                        LEFT JOIN trips t ON t.driver_id = dp.id
                        GROUP BY dp.id, dp.driver_code, u.full_name, u.status
                        ORDER BY dp.id ASC
                        """
                    )
                    drivers = cur.fetchall()

                    cur.execute(
                        """
                        SELECT
                            driver_id,
                            COUNT(*) FILTER (WHERE event = 'DROWSINESS_ALERT') AS drowsiness_alerts,
                            COUNT(*) FILTER (WHERE granted = FALSE AND event <> 'DROWSINESS_ALERT') AS denied_attempts
                        FROM access_logs
                        WHERE driver_id IS NOT NULL
                        GROUP BY driver_id
                        """
                    )
                    log_stats = {row["driver_id"]: row for row in cur.fetchall()}

                    cur.execute(
                        """
                        SELECT
                            t.driver_id,
                            g.trip_id,
                            g.latitude,
                            g.longitude
                        FROM gps_logs g
                        JOIN trips t ON t.id = g.trip_id
                        ORDER BY g.trip_id ASC, g.recorded_at ASC, g.id ASC
                        """
                    )
                    gps_rows = cur.fetchall()

            driver_trip_pts = {}
            for g in gps_rows:
                d_id = g["driver_id"]
                t_id = g["trip_id"]
                driver_trip_pts.setdefault(d_id, {}).setdefault(t_id, []).append(
                    (float(g["latitude"]), float(g["longitude"]))
                )

            report = []
            for d in drivers:
                d_id = d["driver_id"]
                total_km = 0.0
                for pts in driver_trip_pts.get(d_id, {}).values():
                    total_km += _compute_route_km(pts)
                st = log_stats.get(d_id, {})
                report.append({
                    "driver_id": d_id,
                    "driver_code": d["driver_code"],
                    "full_name": d["full_name"],
                    "status": d["status"],
                    "trip_count": int(d["trip_count"] or 0),
                    "total_km": round(total_km, 2),
                    "driving_hours": round(max(0.0, float(d["driving_hours"] or 0.0)), 2),
                    "drowsiness_alerts": int(st.get("drowsiness_alerts") or 0),
                    "denied_attempts": int(st.get("denied_attempts") or 0),
                })

            return jsonify(status="ok", count=len(report), report=report), 200
        except Exception as e:
            print("[ADMIN DRIVER REPORTS ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    @bp.get("/api/admin/audit-logs")
    @admin_api_required
    def admin_audit_logs():
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    _ensure_audit_table(cur)
                    cur.execute(
                        """
                        SELECT id, admin_email, action, entity_type, entity_id, detail, created_at
                        FROM audit_logs
                        ORDER BY created_at DESC, id DESC
                        LIMIT 100
                        """
                    )
                    rows = cur.fetchall()
            logs = [
                {
                    "id": r["id"],
                    "admin_email": r["admin_email"],
                    "action": r["action"],
                    "entity_type": r["entity_type"],
                    "entity_id": r["entity_id"],
                    "detail": r["detail"],
                    "created_at": r["created_at"].isoformat() if r["created_at"] else None,
                }
                for r in rows
            ]
            return jsonify(status="ok", count=len(logs), logs=logs), 200
        except Exception as e:
            print("[ADMIN AUDIT LOGS ERROR]", repr(e))
            return jsonify(status="error", reason="SERVER_ERROR"), 500

    return bp
