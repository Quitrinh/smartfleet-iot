import os
import json
from datetime import datetime, timezone
import psycopg
from psycopg.rows import dict_row
from werkzeug.security import check_password_hash
from functools import wraps

from flask import (
    Response,
    Flask,
    request,
    jsonify,
    render_template,
    session,
    redirect,
    url_for
)

app = Flask(__name__)

app.secret_key = os.environ.get(
    "FLASK_SECRET_KEY",
    "dev-secret-key-change-me"
)

app.config.update(
    SESSION_COOKIE_HTTPONLY=True,
    SESSION_COOKIE_SAMESITE="Lax"
)

# ============================================================
# DATABASE
# ============================================================

def get_db_connection():
    """
    Create a secure connection to Azure PostgreSQL.

    Database credentials are read from Azure App Service
    Environment Variables instead of being hard-coded.
    """

    return psycopg.connect(
        host=os.environ["DB_HOST"],
        port=os.environ.get("DB_PORT", "5432"),
        dbname=os.environ["DB_NAME"],
        user=os.environ["DB_USER"],
        password=os.environ["DB_PASSWORD"],
        sslmode="require",
        connect_timeout=10,
        row_factory=dict_row
    )
# ============================================================
# ADMIN AUTHENTICATION
# ============================================================

def admin_login_required(view_function):

    @wraps(view_function)
    def wrapped_view(*args, **kwargs):

        if not session.get("admin_user_id"):
            return redirect(url_for("login_page"))

        if session.get("admin_role") != "ADMIN":
            session.clear()
            return redirect(url_for("login_page"))

        return view_function(*args, **kwargs)

    return wrapped_view


def admin_api_required(view_function):

    @wraps(view_function)
    def wrapped_api(*args, **kwargs):

        if (
            not session.get("admin_user_id")
            or session.get("admin_role") != "ADMIN"
        ):
            return jsonify({
                "status": "error",
                "authenticated": False,
                "reason": "ADMIN_LOGIN_REQUIRED",
                "message": "Admin authentication required"
            }), 401

        return view_function(*args, **kwargs)

    return wrapped_api

# ============================================================
# ADMIN LOGIN API
# ============================================================

@app.post("/api/auth/login")
def admin_login():

    data = request.get_json(silent=True) or {}

    email = str(data.get("email", "")).strip().lower()
    password = str(data.get("password", ""))

    # --------------------------------------------------------
    # 1. VALIDATE REQUEST
    # --------------------------------------------------------

    if not email or not password:
        return jsonify({
            "status": "error",
            "authenticated": False,
            "reason": "MISSING_FIELDS",
            "message": "Email and password are required"
        }), 400

    try:

        with get_db_connection() as conn:

            with conn.cursor() as cur:

                # ------------------------------------------------
                # 2. FIND USER
                # ------------------------------------------------

                cur.execute(
                    """
                    SELECT
                        id,
                        full_name,
                        email,
                        password_hash,
                        role,
                        status
                    FROM users
                    WHERE LOWER(email) = %s
                    LIMIT 1
                    """,
                    (email,)
                )

                user = cur.fetchone()

        # --------------------------------------------------------
        # 3. USER NOT FOUND
        # --------------------------------------------------------

        if user is None:
            return jsonify({
                "status": "ok",
                "authenticated": False,
                "reason": "INVALID_CREDENTIALS"
            }), 401

        # --------------------------------------------------------
        # 4. ADMIN ONLY
        # --------------------------------------------------------

        if user["role"] != "ADMIN":
            return jsonify({
                "status": "ok",
                "authenticated": False,
                "reason": "ADMIN_REQUIRED"
            }), 403

        # --------------------------------------------------------
        # 5. ACCOUNT MUST BE ACTIVE
        # --------------------------------------------------------

        if user["status"] != "ACTIVE":
            return jsonify({
                "status": "ok",
                "authenticated": False,
                "reason": "ACCOUNT_NOT_ACTIVE"
            }), 403

        # --------------------------------------------------------
        # 6. VERIFY PASSWORD
        # --------------------------------------------------------

        if not check_password_hash(
            user["password_hash"],
            password
        ):
            return jsonify({
                "status": "ok",
                "authenticated": False,
                "reason": "INVALID_CREDENTIALS"
            }), 401

        # --------------------------------------------------------
        # 7. LOGIN SUCCESS
        # --------------------------------------------------------

# --------------------------------------------------------
# 7. CREATE ADMIN SESSION
# --------------------------------------------------------

        session.clear()

        session["admin_user_id"] = user["id"]
        session["admin_name"] = user["full_name"]
        session["admin_email"] = user["email"]
        session["admin_role"] = user["role"]

        return jsonify({
            "status": "ok",
            "authenticated": True,

            "user": {
                "id": user["id"],
                "full_name": user["full_name"],
                "email": user["email"],
                "role": user["role"]
            }

        }), 200

    except Exception as e:

        print("[ADMIN LOGIN ERROR]", repr(e))

        return jsonify({
            "status": "error",
            "authenticated": False,
            "reason": "SERVER_ERROR",
            "message": "Could not login"
        }), 500
    
# ============================================================
# HOME
# ============================================================

@app.get("/")
def home():
    return jsonify({
        "project": "SmartFleet IoT",
        "service": "SmartFleet API",
        "status": "running"
    })

# ============================================================
# WEB - ADMIN LOGIN
# ============================================================

@app.get("/login")
def login_page():

    if session.get("admin_user_id"):
        return redirect(url_for("dashboard"))

    return render_template("login.html")


# ============================================================
# WEB - ADMIN LOGOUT
# ============================================================

@app.post("/logout")
def logout():

    session.clear()

    return jsonify({
        "status": "ok",
        "logged_out": True
    }), 200

# ============================================================
# WEB DASHBOARD
# ============================================================

@app.get("/dashboard")
@admin_login_required
def dashboard():
    return render_template("dashboard.html")


@app.get("/vehicles")
@admin_login_required
def vehicles_page():
    return render_template("vehicles.html")


@app.get("/drivers")
@admin_login_required
def drivers_page():
    return render_template("drivers.html")


@app.get("/trips")
@admin_login_required
def trips_page():
    return render_template("trips.html")


@app.get("/tracking")
@admin_login_required
def tracking_page():
    return render_template("tracking.html")

# ============================================================
# GET ALL DRIVERS
# ============================================================

@app.get("/api/drivers")
@admin_api_required
def get_all_drivers():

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
                        u.status,

                        t.id AS trip_id,
                        t.trip_code,
                        t.status AS trip_status,

                        v.id AS vehicle_id,
                        v.vehicle_code,
                        v.device_id,
                        v.status AS vehicle_status

                    FROM driver_profiles dp

                    JOIN users u
                        ON u.id = dp.user_id

                    LEFT JOIN trips t
                        ON t.driver_id = dp.id
                        AND t.status = 'IN_PROGRESS'

                    LEFT JOIN vehicles v
                        ON v.id = t.vehicle_id

                    ORDER BY dp.id ASC
                    """
                )

                rows = cur.fetchall()

        drivers = []

        for row in rows:

            drivers.append({
                "id": row["id"],
                "user_id": row["user_id"],

                "driver_code": row["driver_code"],
                "full_name": row["full_name"],
                "status": row["status"],

                "trip_id": row["trip_id"],
                "trip_code": row["trip_code"],
                "trip_status": row["trip_status"],

                "vehicle_id": row["vehicle_id"],
                "vehicle_code": row["vehicle_code"],
                "device_id": row["device_id"],
                "vehicle_status": row["vehicle_status"]
            })

        return jsonify({
            "status": "ok",
            "count": len(drivers),
            "drivers": drivers
        }), 200

    except Exception as e:

        print("[GET ALL DRIVERS ERROR]", repr(e))

        return jsonify({
            "status": "error",
            "reason": "SERVER_ERROR",
            "message": "Could not read drivers"
        }), 500

# ============================================================
# HEALTH
# ============================================================

@app.get("/health")
def health():
    return jsonify({
        "status": "ok",
        "service": "smartfleet-api"
    })


# ============================================================
# DATABASE HEALTH CHECK
# ============================================================

@app.get("/health/db")
def health_db():
    try:
        with get_db_connection() as conn:
            with conn.cursor() as cur:

                cur.execute("""
                    SELECT
                        current_database() AS database,
                        current_user AS db_user
                """)

                result = cur.fetchone()

        return jsonify({
            "status": "ok",
            "database": result["database"],
            "db_user": result["db_user"],
            "message": "PostgreSQL connection successful"
        })

    except Exception as e:
        print("DATABASE ERROR:", e)

        return jsonify({
            "status": "error",
            "message": "Database connection failed"
        }), 500


# ============================================================
# DATABASE SUMMARY
# ============================================================

@app.get("/api/db/summary")
@admin_api_required
def database_summary():
    try:
        with get_db_connection() as conn:
            with conn.cursor() as cur:

                cur.execute("SELECT COUNT(*) AS count FROM users")
                users = cur.fetchone()["count"]

                cur.execute(
                    "SELECT COUNT(*) AS count FROM driver_profiles"
                )
                drivers = cur.fetchone()["count"]

                cur.execute(
                    "SELECT COUNT(*) AS count FROM rfid_cards"
                )
                rfid_cards = cur.fetchone()["count"]

                cur.execute(
                    "SELECT COUNT(*) AS count FROM vehicles"
                )
                vehicles = cur.fetchone()["count"]

                cur.execute(
                    "SELECT COUNT(*) AS count FROM trips"
                )
                trips = cur.fetchone()["count"]

        return jsonify({
            "status": "ok",
            "data": {
                "users": users,
                "drivers": drivers,
                "rfid_cards": rfid_cards,
                "vehicles": vehicles,
                "trips": trips
            }
        })

    except Exception as e:
        print("DATABASE ERROR:", e)

        return jsonify({
            "status": "error",
            "message": "Could not read database"
        }), 500


# ============================================================
# HELPER - WRITE ACCESS LOG
# ============================================================

def write_access_log(
    cur,
    driver_id,
    vehicle_id,
    trip_id,
    rfid_uid,
    event,
    granted,
    reason
):
    cur.execute(
        """
        INSERT INTO access_logs (
            driver_id,
            vehicle_id,
            trip_id,
            rfid_uid,
            event,
            granted,
            reason
        )
        VALUES (
            %s, %s, %s, %s, %s, %s, %s
        )
        """,
        (
            driver_id,
            vehicle_id,
            trip_id,
            rfid_uid,
            event,
            granted,
            reason
        )
    )


# ============================================================
# VEHICLE AUTHENTICATION
#
# ESP32 sends:
#
# {
#     "device_id": "TRUCK_001",
#     "rfid_uid": "6B C8 99 8A",
#     "pin": "1234"
# }
#
# ============================================================

@app.post("/api/auth/vehicle")
def auth_vehicle():

    data = request.get_json(silent=True) or {}

    device_id = str(data.get("device_id", "")).strip()
    rfid_uid = str(data.get("rfid_uid", "")).strip().upper()
    pin = str(data.get("pin", "")).strip()

    # --------------------------------------------------------
    # Validate request
    # --------------------------------------------------------

    if not device_id or not rfid_uid or not pin:
        return jsonify({
            "status": "error",
            "granted": False,
            "reason": "MISSING_FIELDS",
            "message": "device_id, rfid_uid and pin are required"
        }), 400

    try:

        with get_db_connection() as conn:

            with conn.cursor() as cur:

                # ====================================================
                # 1. CHECK VEHICLE
                # ====================================================

                cur.execute(
                    """
                    SELECT
                        id,
                        vehicle_code,
                        device_id,
                        status
                    FROM vehicles
                    WHERE device_id = %s
                    """,
                    (device_id,)
                )

                vehicle = cur.fetchone()

                if vehicle is None:
                    return jsonify({
                        "status": "ok",
                        "granted": False,
                        "reason": "VEHICLE_NOT_FOUND"
                    }), 200

                if vehicle["status"] == "DISABLED":
                    return jsonify({
                        "status": "ok",
                        "granted": False,
                        "reason": "VEHICLE_DISABLED"
                    }), 200

                # ====================================================
                # 2. FIND RFID + DRIVER + USER
                # ====================================================

                cur.execute(
                    """
                    SELECT
                        r.id AS rfid_id,
                        r.uid AS rfid_uid,
                        r.status AS rfid_status,

                        dp.id AS driver_id,
                        dp.driver_code,

                        u.id AS user_id,
                        u.full_name,
                        u.role,
                        u.status AS user_status,

                        p.pin_hash

                    FROM rfid_cards r

                    JOIN driver_profiles dp
                        ON dp.id = r.driver_id

                    JOIN users u
                        ON u.id = dp.user_id

                    LEFT JOIN driver_pins p
                        ON p.driver_id = dp.id

                    WHERE REPLACE(REPLACE(REPLACE(UPPER(r.uid), ' ', ''), ':', ''), '-', '') = %s
                    """,
                    ("".join(ch for ch in rfid_uid if ch.isalnum()),)
                )

                driver = cur.fetchone()

                # ====================================================
                # 3. RFID NOT FOUND
                # ====================================================

                if driver is None:

                    write_access_log(
                        cur=cur,
                        driver_id=None,
                        vehicle_id=vehicle["id"],
                        trip_id=None,
                        rfid_uid=rfid_uid,
                        event="VEHICLE_AUTH",
                        granted=False,
                        reason="RFID_NOT_FOUND"
                    )

                    return jsonify({
                        "status": "ok",
                        "granted": False,
                        "reason": "RFID_NOT_FOUND"
                    }), 200

                # ====================================================
                # 4. RFID STATUS
                # ====================================================

                if driver["rfid_status"] != "ACTIVE":

                    write_access_log(
                        cur=cur,
                        driver_id=driver["driver_id"],
                        vehicle_id=vehicle["id"],
                        trip_id=None,
                        rfid_uid=rfid_uid,
                        event="VEHICLE_AUTH",
                        granted=False,
                        reason="RFID_NOT_ACTIVE"
                    )

                    return jsonify({
                        "status": "ok",
                        "granted": False,
                        "reason": "RFID_NOT_ACTIVE"
                    }), 200

                # ====================================================
                # 5. CHECK USER ROLE
                # ====================================================

                if driver["role"] != "DRIVER":

                    write_access_log(
                        cur=cur,
                        driver_id=driver["driver_id"],
                        vehicle_id=vehicle["id"],
                        trip_id=None,
                        rfid_uid=rfid_uid,
                        event="VEHICLE_AUTH",
                        granted=False,
                        reason="NOT_DRIVER"
                    )

                    return jsonify({
                        "status": "ok",
                        "granted": False,
                        "reason": "NOT_DRIVER"
                    }), 200

                # ====================================================
                # 6. CHECK DRIVER ACCOUNT STATUS
                # ====================================================

                if driver["user_status"] != "ACTIVE":

                    write_access_log(
                        cur=cur,
                        driver_id=driver["driver_id"],
                        vehicle_id=vehicle["id"],
                        trip_id=None,
                        rfid_uid=rfid_uid,
                        event="VEHICLE_AUTH",
                        granted=False,
                        reason="DRIVER_NOT_ACTIVE"
                    )

                    return jsonify({
                        "status": "ok",
                        "granted": False,
                        "reason": "DRIVER_NOT_ACTIVE"
                    }), 200

                # ====================================================
                # 7. CHECK WHETHER PIN EXISTS
                # ====================================================

                if not driver["pin_hash"]:

                    write_access_log(
                        cur=cur,
                        driver_id=driver["driver_id"],
                        vehicle_id=vehicle["id"],
                        trip_id=None,
                        rfid_uid=rfid_uid,
                        event="VEHICLE_AUTH",
                        granted=False,
                        reason="PIN_NOT_CONFIGURED"
                    )

                    return jsonify({
                        "status": "ok",
                        "granted": False,
                        "reason": "PIN_NOT_CONFIGURED"
                    }), 200

                # ====================================================
                # 8. VERIFY PIN HASH
                # ====================================================

                pin_valid = check_password_hash(
                    driver["pin_hash"],
                    pin
                )

                if not pin_valid:

                    write_access_log(
                        cur=cur,
                        driver_id=driver["driver_id"],
                        vehicle_id=vehicle["id"],
                        trip_id=None,
                        rfid_uid=rfid_uid,
                        event="VEHICLE_AUTH",
                        granted=False,
                        reason="INVALID_PIN"
                    )

                    return jsonify({
                        "status": "ok",
                        "granted": False,
                        "reason": "INVALID_PIN"
                    }), 200

                # ====================================================
                # 9. CHECK ACTIVE/ASSIGNED TRIP
                # ====================================================

                cur.execute(
                    """
                    SELECT
                        id,
                        trip_code,
                        status,
                        destination_name
                    FROM trips
                    WHERE driver_id = %s
                      AND vehicle_id = %s
                      AND status IN (
                          'ASSIGNED',
                          'READY',
                          'IN_PROGRESS'
                      )
                    ORDER BY created_at DESC
                    LIMIT 1
                    """,
                    (
                        driver["driver_id"],
                        vehicle["id"]
                    )
                )

                trip = cur.fetchone()

                trip_id = trip["id"] if trip else None

                # ====================================================
                # 10. AUTH SUCCESS
                # ====================================================

                write_access_log(
                    cur=cur,
                    driver_id=driver["driver_id"],
                    vehicle_id=vehicle["id"],
                    trip_id=trip_id,
                    rfid_uid=rfid_uid,
                    event="VEHICLE_AUTH",
                    granted=True,
                    reason="AUTHENTICATED"
                )

                response = {
                    "status": "ok",
                    "granted": True,

                    "driver": {
                        "user_id": driver["user_id"],
                        "driver_id": driver["driver_id"],
                        "driver_code": driver["driver_code"],
                        "full_name": driver["full_name"]
                    },

                    "vehicle": {
                        "id": vehicle["id"],
                        "vehicle_code": vehicle["vehicle_code"],
                        "device_id": vehicle["device_id"],
                        "status": vehicle["status"]
                    }
                }

                # Trip is optional at authentication stage.
                if trip:

                    response["trip"] = {
                        "id": trip["id"],
                        "trip_code": trip["trip_code"],
                        "status": trip["status"],
                        "destination_name":
                            trip["destination_name"]
                    }

                else:

                    response["trip"] = None

                return jsonify(response), 200

    except Exception as e:

        print("AUTH DATABASE ERROR:", e)

        return jsonify({
            "status": "error",
            "granted": False,
            "reason": "SERVER_ERROR",
            "message": "Vehicle authentication failed"
        }), 500

# ============================================================
# GET ALL VEHICLES
# ============================================================

@app.get("/api/vehicles")
@admin_api_required
def get_all_vehicles():

    try:

        with get_db_connection() as conn:

            with conn.cursor() as cur:

                cur.execute(
                    """
                    SELECT
                        v.id,
                        v.vehicle_code,
                        v.device_id,
                        v.status,

                        t.id AS trip_id,
                        t.trip_code,
                        t.status AS trip_status,

                        COUNT(g.id) AS gps_count,
                        MAX(g.recorded_at) AS last_gps_at

                    FROM vehicles v

                    LEFT JOIN trips t
                        ON t.vehicle_id = v.id
                        AND t.status = 'IN_PROGRESS'

                    LEFT JOIN gps_logs g
                        ON g.vehicle_id = v.id

                    GROUP BY
                        v.id,
                        v.vehicle_code,
                        v.device_id,
                        v.status,
                        t.id,
                        t.trip_code,
                        t.status

                    ORDER BY v.id ASC
                    """
                )

                rows = cur.fetchall()

        vehicles = []

        for row in rows:

            vehicles.append({
                "id": row["id"],
                "vehicle_code": row["vehicle_code"],
                "device_id": row["device_id"],
                "status": row["status"],

                "trip_id": row["trip_id"],
                "trip_code": row["trip_code"],
                "trip_status": row["trip_status"],

                "gps_count": row["gps_count"],

                "last_gps_at":
                    row["last_gps_at"].isoformat()
                    if row["last_gps_at"]
                    else None
            })

        return jsonify({
            "status": "ok",
            "count": len(vehicles),
            "vehicles": vehicles
        }), 200

    except Exception as e:

        print(
            "[GET ALL VEHICLES ERROR]",
            repr(e)
        )

        return jsonify({
            "status": "error",
            "reason": "SERVER_ERROR",
            "message": "Could not read vehicles"
        }), 500

# ============================================================
# GET ACTIVE FLEET TRACKING
# Latest GPS position of every active trip
# ============================================================

@app.get("/api/tracking/active")
@admin_api_required
def get_active_fleet_tracking():

    try:

        with get_db_connection() as conn:

            with conn.cursor() as cur:

                cur.execute(
                    """
                    SELECT
                        v.id AS vehicle_id,
                        v.vehicle_code,
                        v.device_id,
                        v.status AS vehicle_status,

                        t.id AS trip_id,
                        t.trip_code,
                        t.status AS trip_status,
                        t.origin_name,
                        t.destination_name,
                        t.started_at,

                        d.id AS driver_id,
                        d.driver_code,
                        u.full_name AS driver_name,

                        gps.id AS gps_log_id,
                        gps.latitude,
                        gps.longitude,
                        gps.speed_kmh,
                        gps.satellites,
                        gps.recorded_at AS last_gps_at

                    FROM trips t

                    JOIN vehicles v
                        ON v.id = t.vehicle_id

                    JOIN driver_profiles d
                        ON d.id = t.driver_id

                    JOIN users u
                        ON u.id = d.user_id

                    LEFT JOIN LATERAL (
                        SELECT
                            g.id,
                            g.latitude,
                            g.longitude,
                            g.speed_kmh,
                            g.satellites,
                            g.recorded_at
                        FROM gps_logs g
                        WHERE g.trip_id = t.id
                          AND g.vehicle_id = v.id
                        ORDER BY g.recorded_at DESC
                        LIMIT 1
                    ) gps ON TRUE

                    WHERE t.status = 'IN_PROGRESS'

                    ORDER BY
                        gps.recorded_at DESC NULLS LAST,
                        v.id ASC
                    """
                )

                rows = cur.fetchall()

        vehicles = []

        for row in rows:

            vehicles.append({
                "vehicle_id": row["vehicle_id"],
                "vehicle_code": row["vehicle_code"],
                "device_id": row["device_id"],
                "vehicle_status": row["vehicle_status"],

                "driver_id": row["driver_id"],
                "driver_code": row["driver_code"],
                "driver_name": row["driver_name"],

                "trip_id": row["trip_id"],
                "trip_code": row["trip_code"],
                "trip_status": row["trip_status"],
                "origin_name": row["origin_name"],
                "destination_name": row["destination_name"],

                "started_at":
                    row["started_at"].isoformat()
                    if row["started_at"]
                    else None,

                "gps": {
                    "gps_log_id": row["gps_log_id"],
                    "latitude": row["latitude"],
                    "longitude": row["longitude"],
                    "speed_kmh": row["speed_kmh"],
                    "satellites": row["satellites"],

                    "last_gps_at":
                        row["last_gps_at"].isoformat()
                        if row["last_gps_at"]
                        else None
                },

                "gps_available":
                    row["gps_log_id"] is not None
            })

        return jsonify({
            "status": "ok",
            "count": len(vehicles),
            "vehicles": vehicles
        }), 200

    except Exception as e:

        print(
            "[ACTIVE FLEET TRACKING ERROR]",
            repr(e)
        )

        return jsonify({
            "status": "error",
            "message": "Could not load active fleet tracking."
        }), 500
    
# ============================================================
# COMPLETE TRIP
# ============================================================

@app.post("/api/trips/<int:trip_id>/complete")
@admin_api_required
def complete_trip(trip_id):

    try:

        with get_db_connection() as conn:

            with conn.cursor() as cur:

                # ====================================================
                # 1. FIND + LOCK TRIP
                # ====================================================

                cur.execute(
                    """
                    SELECT
                        id,
                        trip_code,
                        driver_id,
                        vehicle_id,
                        status,
                        started_at,
                        completed_at
                    FROM trips
                    WHERE id = %s
                    FOR UPDATE
                    """,
                    (trip_id,)
                )

                trip = cur.fetchone()

                if trip is None:
                    return jsonify({
                        "status": "ok",
                        "completed": False,
                        "reason": "TRIP_NOT_FOUND"
                    }), 200

                # ====================================================
                # 2. IDEMPOTENT - ALREADY COMPLETED
                # ====================================================

                if trip["status"] == "COMPLETED":

                    return jsonify({
                        "status": "ok",
                        "completed": True,
                        "already_completed": True,

                        "trip": {
                            "id": trip["id"],
                            "trip_code": trip["trip_code"],
                            "status": trip["status"],
                            "completed_at":
                                trip["completed_at"].isoformat()
                                if trip["completed_at"]
                                else None
                        }
                    }), 200

                # ====================================================
                # 3. TRIP MUST BE IN_PROGRESS
                # ====================================================

                if trip["status"] != "IN_PROGRESS":

                    return jsonify({
                        "status": "ok",
                        "completed": False,
                        "reason": "INVALID_TRIP_STATUS",
                        "trip_status": trip["status"]
                    }), 200

                # ====================================================
                # 4. FIND + LOCK VEHICLE
                # ====================================================

                cur.execute(
                    """
                    SELECT
                        id,
                        vehicle_code,
                        device_id,
                        status
                    FROM vehicles
                    WHERE id = %s
                    FOR UPDATE
                    """,
                    (trip["vehicle_id"],)
                )

                vehicle = cur.fetchone()

                if vehicle is None:

                    return jsonify({
                        "status": "ok",
                        "completed": False,
                        "reason": "VEHICLE_NOT_FOUND"
                    }), 200

                # ====================================================
                # 5. COMPLETE TRIP
                # ====================================================

                cur.execute(
                    """
                    UPDATE trips
                    SET
                        status = 'COMPLETED',
                        completed_at = CURRENT_TIMESTAMP
                    WHERE id = %s
                    RETURNING
                        id,
                        trip_code,
                        status,
                        started_at,
                        completed_at
                    """,
                    (trip_id,)
                )

                updated_trip = cur.fetchone()

                # ====================================================
                # 6. RELEASE VEHICLE
                # ====================================================

                cur.execute(
                    """
                    UPDATE vehicles
                    SET status = 'AVAILABLE'
                    WHERE id = %s
                    RETURNING
                        id,
                        vehicle_code,
                        device_id,
                        status
                    """,
                    (trip["vehicle_id"],)
                )

                updated_vehicle = cur.fetchone()

                # ====================================================
                # 7. WRITE ACCESS LOG
                # ====================================================

                write_access_log(
                    cur=cur,
                    driver_id=trip["driver_id"],
                    vehicle_id=trip["vehicle_id"],
                    trip_id=trip["id"],
                    rfid_uid=None,
                    event="TRIP_COMPLETED",
                    granted=True,
                    reason="COMPLETED"
                )

                # ====================================================
                # 8. RESPONSE
                # ====================================================

                return jsonify({
                    "status": "ok",
                    "completed": True,
                    "already_completed": False,

                    "trip": {
                        "id": updated_trip["id"],
                        "trip_code": updated_trip["trip_code"],
                        "status": updated_trip["status"],

                        "started_at":
                            updated_trip["started_at"].isoformat()
                            if updated_trip["started_at"]
                            else None,

                        "completed_at":
                            updated_trip["completed_at"].isoformat()
                            if updated_trip["completed_at"]
                            else None
                    },

                    "vehicle": {
                        "id": updated_vehicle["id"],
                        "vehicle_code":
                            updated_vehicle["vehicle_code"],
                        "device_id":
                            updated_vehicle["device_id"],
                        "status":
                            updated_vehicle["status"]
                    }

                }), 200

    except Exception as e:

        print("[COMPLETE TRIP ERROR]", repr(e))

        return jsonify({
            "status": "error",
            "completed": False,
            "reason": "SERVER_ERROR",
            "message": "Could not complete trip"
        }), 500
    
# ============================================================
# START TRIP
#
# ESP32 / Postman sends:
#
# {
#     "device_id": "TRUCK_001",
#     "trip_id": 1
# }
#
# ============================================================

@app.post("/api/trips/start")
def start_trip():

    data = request.get_json(silent=True) or {}

    device_id = str(data.get("device_id", "")).strip()

    try:
        trip_id = int(data.get("trip_id"))
    except (TypeError, ValueError):
        trip_id = 0

    # --------------------------------------------------------
    # 1. VALIDATE REQUEST
    # --------------------------------------------------------

    if not device_id or trip_id <= 0:

        return jsonify({
            "status": "error",
            "started": False,
            "reason": "MISSING_FIELDS",
            "message": "device_id and trip_id are required"
        }), 400

    try:

        with get_db_connection() as conn:

            with conn.cursor() as cur:

                # ====================================================
                # 2. FIND VEHICLE
                # ====================================================

                cur.execute(
                    """
                    SELECT
                        id,
                        vehicle_code,
                        device_id,
                        status
                    FROM vehicles
                    WHERE device_id = %s
                    FOR UPDATE
                    """,
                    (device_id,)
                )

                vehicle = cur.fetchone()

                if vehicle is None:

                    return jsonify({
                        "status": "ok",
                        "started": False,
                        "reason": "VEHICLE_NOT_FOUND"
                    }), 200

                if vehicle["status"] == "DISABLED":

                    return jsonify({
                        "status": "ok",
                        "started": False,
                        "reason": "VEHICLE_DISABLED"
                    }), 200

                # ====================================================
                # 3. FIND TRIP
                #
                # IMPORTANT:
                # Trip must belong to the vehicle that sent request.
                # ====================================================

                cur.execute(
                    """
                    SELECT
                        t.id,
                        t.trip_code,
                        t.driver_id,
                        t.vehicle_id,
                        t.origin_name,
                        t.destination_name,
                        t.status,
                        t.started_at,

                        dp.driver_code,

                        u.full_name

                    FROM trips t

                    JOIN driver_profiles dp
                        ON dp.id = t.driver_id

                    JOIN users u
                        ON u.id = dp.user_id

                    WHERE t.id = %s
                      AND t.vehicle_id = %s

                    FOR UPDATE
                    """,
                    (
                        trip_id,
                        vehicle["id"]
                    )
                )

                trip = cur.fetchone()

                if trip is None:

                    return jsonify({
                        "status": "ok",
                        "started": False,
                        "reason": "TRIP_NOT_FOUND"
                    }), 200

                # ====================================================
                # 4. HANDLE TRIP STATUS
                # ====================================================

                # Idempotent behavior:
                # if already started, do not start it a second time.
                if trip["status"] == "IN_PROGRESS":

                    return jsonify({
                        "status": "ok",
                        "started": True,
                        "already_started": True,

                        "trip": {
                            "id": trip["id"],
                            "trip_code": trip["trip_code"],
                            "status": trip["status"],
                            "origin_name": trip["origin_name"],
                            "destination_name":
                                trip["destination_name"],
                            "started_at":
                                trip["started_at"].isoformat()
                                if trip["started_at"]
                                else None
                        },

                        "driver": {
                            "driver_code": trip["driver_code"],
                            "full_name": trip["full_name"]
                        },

                        "vehicle": {
                            "id": vehicle["id"],
                            "vehicle_code":
                                vehicle["vehicle_code"],
                            "device_id":
                                vehicle["device_id"],
                            "status":
                                vehicle["status"]
                        }

                    }), 200

                # Only ASSIGNED or READY can start.
                if trip["status"] not in (
                    "ASSIGNED",
                    "READY"
                ):

                    return jsonify({
                        "status": "ok",
                        "started": False,
                        "reason": "INVALID_TRIP_STATUS",
                        "trip_status": trip["status"]
                    }), 200

                # Vehicle must be available before starting.
                if vehicle["status"] != "AVAILABLE":

                    return jsonify({
                        "status": "ok",
                        "started": False,
                        "reason": "VEHICLE_NOT_AVAILABLE",
                        "vehicle_status": vehicle["status"]
                    }), 200

                # ====================================================
                # 5. UPDATE TRIP
                #
                # ASSIGNED / READY
                #       ↓
                # IN_PROGRESS
                # ====================================================

                cur.execute(
                    """
                    UPDATE trips
                    SET
                        status = 'IN_PROGRESS',
                        started_at = CURRENT_TIMESTAMP
                    WHERE id = %s
                    RETURNING
                        id,
                        trip_code,
                        status,
                        started_at
                    """,
                    (trip["id"],)
                )

                updated_trip = cur.fetchone()

                # ====================================================
                # 6. UPDATE VEHICLE
                #
                # AVAILABLE
                #     ↓
                # IN_TRIP
                # ====================================================

                cur.execute(
                    """
                    UPDATE vehicles
                    SET status = 'IN_TRIP'
                    WHERE id = %s
                    RETURNING
                        id,
                        vehicle_code,
                        device_id,
                        status
                    """,
                    (vehicle["id"],)
                )

                updated_vehicle = cur.fetchone()

                # ====================================================
                # 7. WRITE ACCESS LOG
                # ====================================================

                write_access_log(
                    cur=cur,
                    driver_id=trip["driver_id"],
                    vehicle_id=vehicle["id"],
                    trip_id=trip["id"],
                    rfid_uid=None,
                    event="TRIP_STARTED",
                    granted=True,
                    reason="STARTED"
                )

                # Connection context commits transaction on success.

                # ====================================================
                # 8. RESPONSE
                # ====================================================

                return jsonify({

                    "status": "ok",
                    "started": True,
                    "already_started": False,

                    "trip": {
                        "id": updated_trip["id"],
                        "trip_code":
                            updated_trip["trip_code"],
                        "status":
                            updated_trip["status"],
                        "origin_name":
                            trip["origin_name"],
                        "destination_name":
                            trip["destination_name"],
                        "started_at":
                            updated_trip["started_at"].isoformat()
                            if updated_trip["started_at"]
                            else None
                    },

                    "driver": {
                        "driver_code":
                            trip["driver_code"],
                        "full_name":
                            trip["full_name"]
                    },

                    "vehicle": {
                        "id":
                            updated_vehicle["id"],
                        "vehicle_code":
                            updated_vehicle["vehicle_code"],
                        "device_id":
                            updated_vehicle["device_id"],
                        "status":
                            updated_vehicle["status"]
                    }

                }), 200

    except Exception as e:

        print("START TRIP DATABASE ERROR:", e)

        return jsonify({
            "status": "error",
            "started": False,
            "reason": "SERVER_ERROR",
            "message": "Could not start trip"
        }), 500


# ============================================================
# GET ALL TRIPS
# ============================================================

@app.get("/api/trips")
@admin_api_required
def get_all_trips():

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

                        v.id AS vehicle_id,
                        v.vehicle_code,
                        v.device_id,
                        v.status AS vehicle_status,

                        dp.id AS driver_id,
                        dp.driver_code,

                        u.full_name AS driver_name,

                        COUNT(g.id) AS gps_count

                    FROM trips t

                    JOIN vehicles v
                        ON v.id = t.vehicle_id

                    JOIN driver_profiles dp
                        ON dp.id = t.driver_id

                    JOIN users u
                        ON u.id = dp.user_id

                    LEFT JOIN gps_logs g
                        ON g.trip_id = t.id

                    GROUP BY
                        t.id,
                        t.trip_code,
                        t.status,
                        t.origin_name,
                        t.destination_name,
                        t.started_at,

                        v.id,
                        v.vehicle_code,
                        v.device_id,
                        v.status,

                        dp.id,
                        dp.driver_code,

                        u.full_name

                    ORDER BY t.id DESC
                    """
                )

                rows = cur.fetchall()

        trips = []

        for row in rows:

            trips.append({
                "id": row["id"],
                "trip_code": row["trip_code"],
                "status": row["status"],

                "origin_name": row["origin_name"],
                "destination_name": row["destination_name"],

                "started_at":
                    row["started_at"].isoformat()
                    if row["started_at"]
                    else None,

                "vehicle_id": row["vehicle_id"],
                "vehicle_code": row["vehicle_code"],
                "device_id": row["device_id"],
                "vehicle_status": row["vehicle_status"],

                "driver_id": row["driver_id"],
                "driver_code": row["driver_code"],
                "driver_name": row["driver_name"],

                "gps_count": row["gps_count"]
            })

        return jsonify({
            "status": "ok",
            "count": len(trips),
            "trips": trips
        }), 200


    except Exception as e:

        print(
            "[GET ALL TRIPS ERROR]",
            repr(e)
        )

        return jsonify({
            "status": "error",
            "reason": "SERVER_ERROR",
            "message": "Could not read trips"
        }), 500


# ============================================================
# ACCESS EVENT
# Existing endpoint - keep for compatibility with ESP32
# ============================================================

@app.post("/api/access")
def access():

    data = request.get_json(silent=True) or {}

    device_id = str(data.get("device_id", "")).strip()
    event_name = str(data.get("event", "DEVICE_EVENT")).strip().upper()[:64] or "DEVICE_EVENT"
    user_code = str(data.get("user_id", "")).strip()
    rfid_uid = str(data.get("rfid_uid", "")).strip().upper() or None

    lat = data.get("latitude")
    lng = data.get("longitude")
    coord_note = ""
    try:
        if lat is not None and lng is not None:
            lat_f = float(lat)
            lng_f = float(lng)
            if not (lat_f == 0.0 and lng_f == 0.0):
                coord_note = f" @ ({lat_f:.6f}, {lng_f:.6f})"
    except (TypeError, ValueError):
        coord_note = ""

    reason_text = f"{event_name}{coord_note}"[:120]
    logged_to_db = False

    if device_id:
        try:
            with get_db_connection() as conn:
                with conn.cursor() as cur:
                    cur.execute(
                        """
                        SELECT id
                        FROM vehicles
                        WHERE device_id = %s
                        LIMIT 1
                        """,
                        (device_id,)
                    )
                    veh = cur.fetchone()
                    vehicle_id = veh["id"] if veh else None

                    driver_id = None
                    trip_id = None

                    if vehicle_id is not None:
                        cur.execute(
                            """
                            SELECT id, driver_id
                            FROM trips
                            WHERE vehicle_id = %s
                              AND status = 'IN_PROGRESS'
                            ORDER BY started_at DESC NULLS LAST, id DESC
                            LIMIT 1
                            """,
                            (vehicle_id,)
                        )
                        active_trip = cur.fetchone()
                        if active_trip:
                            trip_id = active_trip["id"]
                            driver_id = active_trip["driver_id"]

                    if driver_id is None and user_code:
                        cur.execute(
                            """
                            SELECT id
                            FROM driver_profiles
                            WHERE driver_code = %s
                            LIMIT 1
                            """,
                            (user_code,)
                        )
                        drv = cur.fetchone()
                        if drv:
                            driver_id = drv["id"]

                    granted_flag = event_name not in (
                        "DROWSINESS_ALERT",
                        "ACCESS_DENIED",
                        "TAMPER_ALERT"
                    )

                    write_access_log(
                        cur=cur,
                        driver_id=driver_id,
                        vehicle_id=vehicle_id,
                        trip_id=trip_id,
                        rfid_uid=rfid_uid,
                        event=event_name,
                        granted=granted_flag,
                        reason=reason_text
                    )
                    logged_to_db = True
        except Exception as e:
            print("[POST ACCESS EVENT DB ERROR]", repr(e))

    return jsonify({
        "status": "ok",
        "saved": logged_to_db,
        "message": "Access event received",
        "received": data,
        "timestamp": datetime.now(timezone.utc).isoformat()
    })

# ============================================================
# GET ALL ACCESS LOGS
# ============================================================

@app.get("/api/access-logs")
@admin_api_required
def get_access_logs():
    try:
        with get_db_connection() as conn:
            with conn.cursor() as cur:

                cur.execute(
                    """
                    SELECT
                        al.id,
                        al.rfid_uid,
                        al.event,
                        al.granted,
                        al.reason,
                        al.created_at,

                        dp.id AS driver_id,
                        dp.driver_code,

                        u.full_name AS driver_name,

                        v.id AS vehicle_id,
                        v.vehicle_code,
                        v.device_id,

                        t.id AS trip_id,
                        t.trip_code

                    FROM access_logs al

                    LEFT JOIN driver_profiles dp
                        ON dp.id = al.driver_id

                    LEFT JOIN users u
                        ON u.id = dp.user_id

                    LEFT JOIN vehicles v
                        ON v.id = al.vehicle_id

                    LEFT JOIN trips t
                        ON t.id = al.trip_id

                    ORDER BY al.created_at DESC
                    """
                )

                rows = cur.fetchall()

        logs = []

        for row in rows:
            logs.append({
                "id": row["id"],

                "driver_id": row["driver_id"],
                "driver_code": row["driver_code"],
                "driver_name": row["driver_name"],

                "vehicle_id": row["vehicle_id"],
                "vehicle_code": row["vehicle_code"],
                "device_id": row["device_id"],

                "trip_id": row["trip_id"],
                "trip_code": row["trip_code"],

                "rfid_uid": row["rfid_uid"],
                "event": row["event"],
                "granted": row["granted"],
                "reason": row["reason"],

                "created_at":
                    row["created_at"].isoformat()
                    if row["created_at"]
                    else None
            })

        return jsonify({
            "status": "ok",
            "count": len(logs),
            "logs": logs
        }), 200

    except Exception as e:

        print("[GET ACCESS LOGS ERROR]", repr(e))

        return jsonify({
            "status": "error",
            "reason": "SERVER_ERROR",
            "message": "Could not read access logs"
        }), 500

# ============================================================
# DASHBOARD SUMMARY
# ============================================================

@app.get("/api/dashboard/summary")
@admin_api_required
def get_dashboard_summary():
    try:
        with get_db_connection() as conn:
            with conn.cursor() as cur:

                # ====================================================
                # 1. DRIVERS
                # ====================================================

                cur.execute(
                    """
                    SELECT
                        COUNT(dp.id) AS total_drivers,

                        COUNT(dp.id) FILTER (
                            WHERE u.status = 'ACTIVE'
                        ) AS active_drivers

                    FROM driver_profiles dp

                    JOIN users u
                        ON u.id = dp.user_id
                    """
                )

                driver_stats = cur.fetchone()

                # ====================================================
                # 2. VEHICLES
                # ====================================================

                cur.execute(
                    """
                    SELECT
                        COUNT(*) AS total_vehicles,

                        COUNT(*) FILTER (
                            WHERE status = 'AVAILABLE'
                        ) AS available_vehicles,

                        COUNT(*) FILTER (
                            WHERE status = 'IN_TRIP'
                        ) AS vehicles_in_trip,

                        COUNT(*) FILTER (
                            WHERE status = 'MAINTENANCE'
                        ) AS maintenance_vehicles,

                        COUNT(*) FILTER (
                            WHERE status = 'DISABLED'
                        ) AS disabled_vehicles

                    FROM vehicles
                    """
                )

                vehicle_stats = cur.fetchone()

                # ====================================================
                # 3. TRIPS
                # ====================================================

                cur.execute(
                    """
                    SELECT
                        COUNT(*) AS total_trips,

                        COUNT(*) FILTER (
                            WHERE status = 'IN_PROGRESS'
                        ) AS active_trips,

                        COUNT(*) FILTER (
                            WHERE status = 'COMPLETED'
                        ) AS completed_trips,

                        COUNT(*) FILTER (
                            WHERE status = 'CANCELLED'
                        ) AS cancelled_trips

                    FROM trips
                    """
                )

                trip_stats = cur.fetchone()

                # ====================================================
                # 4. GPS
                # ====================================================

                cur.execute(
                    """
                    SELECT
                        COUNT(*) AS total_gps_logs,
                        MAX(recorded_at) AS last_gps_at

                    FROM gps_logs
                    """
                )

                gps_stats = cur.fetchone()

                # ====================================================
                # 5. ACCESS LOGS
                # ====================================================

                cur.execute(
                    """
                    SELECT
                        COUNT(*) AS total_access_logs,

                        COUNT(*) FILTER (
                            WHERE granted = TRUE
                        ) AS granted_access,

                        COUNT(*) FILTER (
                            WHERE granted = FALSE
                        ) AS denied_access

                    FROM access_logs
                    """
                )

                access_stats = cur.fetchone()

        # ============================================================
        # RESPONSE
        # ============================================================

        return jsonify({
            "status": "ok",

            "summary": {

                "drivers": {
                    "total": driver_stats["total_drivers"],
                    "active": driver_stats["active_drivers"]
                },

                "vehicles": {
                    "total": vehicle_stats["total_vehicles"],
                    "available": vehicle_stats["available_vehicles"],
                    "in_trip": vehicle_stats["vehicles_in_trip"],
                    "maintenance": vehicle_stats["maintenance_vehicles"],
                    "disabled": vehicle_stats["disabled_vehicles"]
                },

                "trips": {
                    "total": trip_stats["total_trips"],
                    "active": trip_stats["active_trips"],
                    "completed": trip_stats["completed_trips"],
                    "cancelled": trip_stats["cancelled_trips"]
                },

                "gps": {
                    "total_logs": gps_stats["total_gps_logs"],

                    "last_gps_at":
                        gps_stats["last_gps_at"].isoformat()
                        if gps_stats["last_gps_at"]
                        else None
                },

                "access": {
                    "total": access_stats["total_access_logs"],
                    "granted": access_stats["granted_access"],
                    "denied": access_stats["denied_access"]
                }
            }

        }), 200

    except Exception as e:

        print("[DASHBOARD SUMMARY ERROR]", repr(e))

        return jsonify({
            "status": "error",
            "reason": "SERVER_ERROR",
            "message": "Could not load dashboard summary"
        }), 500
# ============================================================
# GPS LOCATION
# ============================================================
#
# ESP32 sends:
#
# {
#     "device_id": "TRUCK_001",
#     "trip_id": 1,
#     "latitude": 10.75,
#     "longitude": 106.67,
#     "speed_kmh": 25.5,
#     "satellites": 8
# }
#
# Backend:
#
# 1. Validate JSON
# 2. Validate data types
# 3. Validate GPS coordinates
# 4. Find vehicle using device_id
# 5. Find trip using trip_id
# 6. Verify trip belongs to vehicle
# 7. Verify trip is IN_PROGRESS
# 8. Verify vehicle is IN_TRIP
# 9. Insert into gps_logs
#
# ============================================================

@app.post("/api/gps")
def save_gps_location():

    # ========================================================
    # 1. READ JSON
    # ========================================================

    data = request.get_json(silent=True)

    if not data:

        return jsonify({
            "status": "error",
            "saved": False,
            "reason": "INVALID_JSON"
        }), 400


    # ========================================================
    # 2. GET FIELDS
    # ========================================================

    device_id = str(
        data.get("device_id", "")
    ).strip()

    trip_id = data.get("trip_id")

    latitude = data.get("latitude")

    longitude = data.get("longitude")

    # Optional fields
    speed_kmh = data.get("speed_kmh")

    satellites = data.get("satellites")


    # ========================================================
    # 3. REQUIRED FIELDS
    # ========================================================

    if (
        not device_id
        or trip_id is None
        or latitude is None
        or longitude is None
    ):

        return jsonify({
            "status": "error",
            "saved": False,
            "reason": "MISSING_FIELDS",
            "message":
                "device_id, trip_id, latitude and longitude are required"
        }), 400


    # ========================================================
    # 4. CONVERT DATA TYPES
    # ========================================================

    try:

        trip_id = int(trip_id)

        latitude = float(latitude)

        longitude = float(longitude)

        if speed_kmh is not None:
            speed_kmh = float(speed_kmh)

        if satellites is not None:
            satellites = int(satellites)

    except (TypeError, ValueError):

        return jsonify({
            "status": "error",
            "saved": False,
            "reason": "INVALID_DATA_TYPE"
        }), 400


    # ========================================================
    # 5. VALIDATE TRIP ID
    # ========================================================

    if trip_id <= 0:

        return jsonify({
            "status": "error",
            "saved": False,
            "reason": "INVALID_TRIP_ID"
        }), 400


    # ========================================================
    # 6. VALIDATE LATITUDE
    # ========================================================

    if not (-90.0 <= latitude <= 90.0):

        return jsonify({
            "status": "error",
            "saved": False,
            "reason": "INVALID_LATITUDE"
        }), 400


    # ========================================================
    # 7. VALIDATE LONGITUDE
    # ========================================================

    if not (-180.0 <= longitude <= 180.0):

        return jsonify({
            "status": "error",
            "saved": False,
            "reason": "INVALID_LONGITUDE"
        }), 400


    # ========================================================
    # 8. VALIDATE SPEED
    # ========================================================

    if speed_kmh is not None and speed_kmh < 0:

        return jsonify({
            "status": "error",
            "saved": False,
            "reason": "INVALID_SPEED"
        }), 400


    # ========================================================
    # 9. VALIDATE SATELLITES
    # ========================================================

    if satellites is not None and satellites < 0:

        return jsonify({
            "status": "error",
            "saved": False,
            "reason": "INVALID_SATELLITES"
        }), 400


    # ========================================================
    # 10. DATABASE
    # ========================================================

    try:

        # IMPORTANT:
        # Use the same psycopg connection as Auth and Start Trip.
        #
        # Do NOT use:
        #
        # with engine.begin() as conn:
        #
        # here.

        with get_db_connection() as conn:

            with conn.cursor() as cur:

                # =================================================
                # 11. FIND VEHICLE
                # =================================================

                cur.execute(
                    """
                    SELECT
                        id,
                        vehicle_code,
                        device_id,
                        status
                    FROM vehicles
                    WHERE device_id = %s
                    LIMIT 1
                    """,
                    (device_id,)
                )

                vehicle = cur.fetchone()


                if vehicle is None:

                    return jsonify({
                        "status": "ok",
                        "saved": False,
                        "reason": "VEHICLE_NOT_FOUND"
                    }), 200


                # =================================================
                # 12. CHECK VEHICLE STATUS
                # =================================================

                if vehicle["status"] == "DISABLED":

                    return jsonify({
                        "status": "ok",
                        "saved": False,
                        "reason": "VEHICLE_DISABLED"
                    }), 200


                # =================================================
                # 13. FIND TRIP
                # =================================================

                cur.execute(
                    """
                    SELECT
                        id,
                        trip_code,
                        driver_id,
                        vehicle_id,
                        origin_name,
                        destination_name,
                        status,
                        started_at
                    FROM trips
                    WHERE id = %s
                    LIMIT 1
                    """,
                    (trip_id,)
                )

                trip = cur.fetchone()


                if trip is None:

                    return jsonify({
                        "status": "ok",
                        "saved": False,
                        "reason": "TRIP_NOT_FOUND"
                    }), 200


                # =================================================
                # 14. VERIFY TRIP -> VEHICLE
                # =================================================

                if trip["vehicle_id"] != vehicle["id"]:

                    return jsonify({
                        "status": "ok",
                        "saved": False,
                        "reason": "TRIP_VEHICLE_MISMATCH"
                    }), 200


                # =================================================
                # 15. TRIP MUST BE IN_PROGRESS
                # =================================================

                if trip["status"] != "IN_PROGRESS":

                    return jsonify({
                        "status": "ok",
                        "saved": False,
                        "reason": "TRIP_NOT_IN_PROGRESS",
                        "trip_status": trip["status"]
                    }), 200


                # =================================================
                # 16. VEHICLE MUST BE IN_TRIP
                # =================================================

                if vehicle["status"] != "IN_TRIP":

                    return jsonify({
                        "status": "ok",
                        "saved": False,
                        "reason": "VEHICLE_NOT_IN_TRIP",
                        "vehicle_status": vehicle["status"]
                    }), 200


                # =================================================
                # 17. INSERT GPS LOG
                # =================================================

                cur.execute(
                    """
                    INSERT INTO gps_logs (
                        trip_id,
                        vehicle_id,
                        latitude,
                        longitude,
                        speed_kmh,
                        satellites
                    )
                    VALUES (
                        %s,
                        %s,
                        %s,
                        %s,
                        %s,
                        %s
                    )
                    RETURNING
                        id,
                        trip_id,
                        vehicle_id,
                        latitude,
                        longitude,
                        speed_kmh,
                        satellites,
                        recorded_at
                    """,
                    (
                        trip["id"],
                        vehicle["id"],
                        latitude,
                        longitude,
                        speed_kmh,
                        satellites
                    )
                )

                gps_log = cur.fetchone()


            # =====================================================
            # psycopg connection context commits automatically
            # when no exception occurs.
            # =====================================================


        # ========================================================
        # 18. SUCCESS RESPONSE
        # ========================================================

        return jsonify({

            "status": "ok",

            "saved": True,

            "gps_log": {

                "id":
                    gps_log["id"],

                "trip_id":
                    gps_log["trip_id"],

                "vehicle_id":
                    gps_log["vehicle_id"],

                "latitude":
                    gps_log["latitude"],

                "longitude":
                    gps_log["longitude"],

                "speed_kmh":
                    gps_log["speed_kmh"],

                "satellites":
                    gps_log["satellites"],

                "recorded_at":
                    gps_log["recorded_at"].isoformat()
                    if gps_log["recorded_at"]
                    else None
            },

            "trip": {

                "id":
                    trip["id"],

                "trip_code":
                    trip["trip_code"],

                "status":
                    trip["status"],

                "origin_name":
                    trip["origin_name"],

                "destination_name":
                    trip["destination_name"]
            },

            "vehicle": {

                "id":
                    vehicle["id"],

                "vehicle_code":
                    vehicle["vehicle_code"],

                "device_id":
                    vehicle["device_id"],

                "status":
                    vehicle["status"]
            },

            "capture_requested": _get_capture_command(device_id)

        }), 200


    # ========================================================
    # 19. SERVER ERROR
    # ========================================================

    except Exception as e:

        # Print actual exception to Azure logs.
        # Do not return database internals to production clients.
        print(
            "[GPS DATABASE ERROR]",
            repr(e)
        )

        return jsonify({
            "status": "error",
            "saved": False,
            "reason": "SERVER_ERROR",
            "message": "Could not save GPS location"
        }), 500

# ============================================================
# GET LATEST VEHICLE LOCATION
# ============================================================

@app.get("/api/vehicles/<device_id>/location")
@admin_api_required
def get_vehicle_location(device_id):

    device_id = str(device_id).strip()

    if not device_id:
        return jsonify({
            "status": "error",
            "reason": "INVALID_DEVICE_ID"
        }), 400

    try:

        with get_db_connection() as conn:

            with conn.cursor() as cur:

                # ------------------------------------------------
                # FIND VEHICLE
                # ------------------------------------------------

                cur.execute(
                    """
                    SELECT
                        id,
                        vehicle_code,
                        device_id,
                        status
                    FROM vehicles
                    WHERE device_id = %s
                    LIMIT 1
                    """,
                    (device_id,)
                )

                vehicle = cur.fetchone()

                if vehicle is None:
                    return jsonify({
                        "status": "ok",
                        "found": False,
                        "reason": "VEHICLE_NOT_FOUND"
                    }), 200


                # ------------------------------------------------
                # GET LATEST GPS
                # ------------------------------------------------

                cur.execute(
                    """
                    SELECT
                        g.id,
                        g.trip_id,
                        g.latitude,
                        g.longitude,
                        g.speed_kmh,
                        g.satellites,
                        g.recorded_at,

                        t.trip_code,
                        t.status AS trip_status,
                        t.origin_name,
                        t.destination_name

                    FROM gps_logs g

                    JOIN trips t
                        ON t.id = g.trip_id

                    WHERE g.vehicle_id = %s

                    ORDER BY g.recorded_at DESC, g.id DESC

                    LIMIT 1
                    """,
                    (vehicle["id"],)
                )

                gps = cur.fetchone()


        if gps is None:

            return jsonify({
                "status": "ok",
                "found": False,

                "vehicle": {
                    "id": vehicle["id"],
                    "vehicle_code": vehicle["vehicle_code"],
                    "device_id": vehicle["device_id"],
                    "status": vehicle["status"]
                },

                "reason": "NO_GPS_DATA"

            }), 200


        return jsonify({

            "status": "ok",
            "found": True,

            "vehicle": {
                "id": vehicle["id"],
                "vehicle_code": vehicle["vehicle_code"],
                "device_id": vehicle["device_id"],
                "status": vehicle["status"]
            },

            "trip": {
                "id": gps["trip_id"],
                "trip_code": gps["trip_code"],
                "status": gps["trip_status"],
                "origin_name": gps["origin_name"],
                "destination_name": gps["destination_name"]
            },

            "location": {
                "gps_log_id": gps["id"],
                "latitude": gps["latitude"],
                "longitude": gps["longitude"],
                "speed_kmh": gps["speed_kmh"],
                "satellites": gps["satellites"],
                "recorded_at":
                    gps["recorded_at"].isoformat()
                    if gps["recorded_at"]
                    else None
            }

        }), 200


    except Exception as e:

        print(
            "[GET VEHICLE LOCATION ERROR]",
            repr(e)
        )

        return jsonify({
            "status": "error",
            "reason": "SERVER_ERROR",
            "message": "Could not read vehicle location"
        }), 500

# ============================================================
# GET TRIP GPS HISTORY
# ============================================================

@app.get("/api/trips/<int:trip_id>/gps")
@admin_api_required
def get_trip_gps_history(trip_id):

    if trip_id <= 0:
        return jsonify({
            "status": "error",
            "reason": "INVALID_TRIP_ID"
        }), 400

    try:

        with get_db_connection() as conn:

            with conn.cursor() as cur:

                # ------------------------------------------------
                # FIND TRIP
                # ------------------------------------------------

                cur.execute(
                    """
                    SELECT
                        t.id,
                        t.trip_code,
                        t.vehicle_id,
                        t.origin_name,
                        t.destination_name,
                        t.status,
                        t.started_at,

                        v.vehicle_code,
                        v.device_id,
                        v.status AS vehicle_status

                    FROM trips t

                    JOIN vehicles v
                        ON v.id = t.vehicle_id

                    WHERE t.id = %s

                    LIMIT 1
                    """,
                    (trip_id,)
                )

                trip = cur.fetchone()


                if trip is None:
                    return jsonify({
                        "status": "ok",
                        "found": False,
                        "reason": "TRIP_NOT_FOUND"
                    }), 200


                # ------------------------------------------------
                # GET GPS POINTS
                # ------------------------------------------------

                cur.execute(
                    """
                    SELECT
                        id,
                        latitude,
                        longitude,
                        speed_kmh,
                        satellites,
                        recorded_at

                    FROM gps_logs

                    WHERE trip_id = %s

                    ORDER BY recorded_at ASC, id ASC
                    """,
                    (trip_id,)
                )

                rows = cur.fetchall()


        points = []

        for row in rows:

            points.append({
                "gps_log_id": row["id"],
                "latitude": row["latitude"],
                "longitude": row["longitude"],
                "speed_kmh": row["speed_kmh"],
                "satellites": row["satellites"],
                "recorded_at":
                    row["recorded_at"].isoformat()
                    if row["recorded_at"]
                    else None
            })


        return jsonify({

            "status": "ok",
            "found": True,

            "trip": {
                "id": trip["id"],
                "trip_code": trip["trip_code"],
                "status": trip["status"],
                "origin_name": trip["origin_name"],
                "destination_name": trip["destination_name"],
                "started_at":
                    trip["started_at"].isoformat()
                    if trip["started_at"]
                    else None
            },

            "vehicle": {
                "vehicle_code": trip["vehicle_code"],
                "device_id": trip["device_id"],
                "status": trip["vehicle_status"]
            },

            "point_count": len(points),

            "points": points

        }), 200


    except Exception as e:

        print(
            "[GET TRIP GPS ERROR]",
            repr(e)
        )

        return jsonify({
            "status": "error",
            "reason": "SERVER_ERROR",
            "message": "Could not read trip GPS history"
        }), 500



# ============================================================
# CAMERA CLOUD & EVENT-DRIVEN ARCHIVE (DROWSY ALERT + ON-DEMAND)
# ESP32 (Core 1 AI 16+ FPS -> Core 0 A7680C 115200) -> Azure Flask
# ============================================================

# Ảnh mới nhất & cờ lệnh đặt trên /tmp (ổ đĩa cục bộ siêu nhanh, tránh khóa SMB)
CAMERA_DIR = os.path.join("/tmp", "smartfleet_camera")
os.makedirs(CAMERA_DIR, exist_ok=True)

# Kho ảnh lịch sử (Buồn ngủ & Theo yêu cầu Admin) ghi vào /home/site bền vững
_PERSIST_ROOT = "/home/site" if os.path.isdir("/home/site") and os.access("/home/site", os.W_OK) else "/tmp"
CAMERA_HISTORY_DIR = os.path.join(_PERSIST_ROOT, "smartfleet_camera_history")
os.makedirs(CAMERA_HISTORY_DIR, exist_ok=True)

CAPTURE_CMD_TTL_SEC = 90
MAX_ARCHIVED_SNAPSHOTS = 60

def _write_json_atomic(meta_path, payload):
    tmp_path = meta_path + ".tmp"
    with open(tmp_path, "w", encoding="utf-8") as mf:
        json.dump(payload, mf)
    os.replace(tmp_path, meta_path)

def _read_json_safe(meta_path):
    if not os.path.isfile(meta_path):
        return None
    try:
        with open(meta_path, "r", encoding="utf-8") as mf:
            return json.load(mf)
    except Exception:
        return None

def _safe_camera_device_id(value):
    value = str(value or "").strip()
    if not value:
        return None
    if not all(ch.isalnum() or ch in ("-", "_") for ch in value):
        return None
    return value[:80]

def _safe_snapshot_filename(value):
    value = str(value or "").strip()
    if not value or "/" in value or "\\" in value or ".." in value:
        return None
    if not value.endswith(".jpg"):
        return None
    if not all(ch.isalnum() or ch in ("-", "_", ".") for ch in value):
        return None
    return value[:120]

def _set_capture_command(device_id, requested):
    cmd_path = os.path.join(CAMERA_DIR, f"{device_id}.cmd.json")
    if requested:
        _write_json_atomic(cmd_path, {
            "capture_requested": True,
            "requested_at": datetime.now(timezone.utc).timestamp()
        })
    else:
        _write_json_atomic(cmd_path, {
            "capture_requested": False,
            "requested_at": 0
        })

def _get_capture_command(device_id):
    if not device_id:
        return False
    cmd_path = os.path.join(CAMERA_DIR, f"{device_id}.cmd.json")
    data = _read_json_safe(cmd_path)
    if not isinstance(data, dict) or not data.get("capture_requested"):
        return False
    req_at = float(data.get("requested_at", 0) or 0)
    now_epoch = datetime.now(timezone.utc).timestamp()
    if (now_epoch - req_at) > CAPTURE_CMD_TTL_SEC:
        _set_capture_command(device_id, False)
        return False
    return True

def _archive_camera_snapshot(device_id, jpeg_bytes, kind, trip_id, captured_at, face, perclos, eye_ms):
    dev_dir = os.path.join(CAMERA_HISTORY_DIR, device_id)
    os.makedirs(dev_dir, exist_ok=True)

    now_ms = int(datetime.now(timezone.utc).timestamp() * 1000)
    prefix = "alert" if kind == "DROWSINESS_ALERT" else ("manual" if kind in ("ADMIN_REQUEST", "MANUAL") else "snap")
    filename = f"{prefix}_{now_ms}_trip{trip_id}.jpg"
    file_path = os.path.join(dev_dir, filename)

    tmp_img = file_path + ".tmp"
    with open(tmp_img, "wb") as f:
        f.write(jpeg_bytes)
    os.replace(tmp_img, file_path)

    index_path = os.path.join(dev_dir, "index.json")
    items = _read_json_safe(index_path)
    if not isinstance(items, list):
        items = []

    entry = {
        "filename": filename,
        "kind": kind,
        "trip_id": trip_id,
        "captured_at": captured_at,
        "size_bytes": len(jpeg_bytes),
        "face_detected": face,
        "perclos": perclos,
        "eye_ms": eye_ms,
        "image_url": f"/api/camera/history/{device_id}/{filename}"
    }
    items.insert(0, entry)

    # Giữ tối đa MAX_ARCHIVED_SNAPSHOTS ảnh, xóa gọn file cũ nhất
    if len(items) > MAX_ARCHIVED_SNAPSHOTS:
        removed = items[MAX_ARCHIVED_SNAPSHOTS:]
        items = items[:MAX_ARCHIVED_SNAPSHOTS]
        for old in removed:
            old_name = _safe_snapshot_filename(old.get("filename"))
            if old_name:
                old_fp = os.path.join(dev_dir, old_name)
                if os.path.isfile(old_fp):
                    try:
                        os.remove(old_fp)
                    except OSError:
                        pass

    _write_json_atomic(index_path, items)
    return entry

@app.post("/api/camera/request/<device_id>")
@admin_api_required
def camera_request_capture(device_id):
    device_id = _safe_camera_device_id(device_id)
    if not device_id:
        return jsonify(status="error", reason="INVALID_DEVICE_ID"), 400

    _set_capture_command(device_id, True)
    return jsonify(
        status="ok",
        device_id=device_id,
        capture_requested=True
    ), 200

@app.get("/api/camera/command/<device_id>")
def camera_get_command(device_id):
    device_id = _safe_camera_device_id(device_id)
    if not device_id:
        return jsonify(status="error", reason="INVALID_DEVICE_ID"), 400

    return jsonify(
        status="ok",
        device_id=device_id,
        capture_requested=_get_capture_command(device_id)
    ), 200

@app.post("/api/camera/upload")
def camera_upload():
    device_id = _safe_camera_device_id(request.args.get("device_id"))
    trip_text = str(request.args.get("trip_id", "")).strip()
    is_alert = str(request.args.get("alert", "0")).strip() in ("1", "true", "yes")
    is_manual = str(request.args.get("manual", "0")).strip() in ("1", "true", "yes")
    face_detected = str(request.args.get("face", "0")).strip() in ("1", "true", "yes")

    try:
        perclos = round(float(request.args.get("perclos", "0") or 0.0), 1)
    except (TypeError, ValueError):
        perclos = 0.0

    try:
        eye_ms = max(0, int(request.args.get("eye_ms", "0") or 0))
    except (TypeError, ValueError):
        eye_ms = 0

    if not device_id:
        return jsonify(status="error", uploaded=False, reason="INVALID_DEVICE_ID"), 400

    try:
        trip_id = int(trip_text)
    except (TypeError, ValueError):
        return jsonify(status="error", uploaded=False, reason="INVALID_TRIP_ID"), 400

    if trip_id <= 0:
        return jsonify(status="error", uploaded=False, reason="INVALID_TRIP_ID"), 400

    if (request.content_type or "").split(";")[0].strip().lower() != "image/jpeg":
        return jsonify(status="error", uploaded=False,
                       reason="CONTENT_TYPE_MUST_BE_IMAGE_JPEG"), 415

    jpeg = request.get_data(cache=False)

    if not jpeg or len(jpeg) > 2 * 1024 * 1024:
        return jsonify(status="error", uploaded=False, reason="INVALID_JPEG_SIZE"), 400

    if len(jpeg) < 4 or jpeg[:2] != b"\xff\xd8" or jpeg[-2:] != b"\xff\xd9":
        return jsonify(status="error", uploaded=False, reason="INVALID_JPEG_DATA"), 400

    path = os.path.join(CAMERA_DIR, f"{device_id}.jpg")
    temp = path + ".tmp"

    with open(temp, "wb") as f:
        f.write(jpeg)
    os.replace(temp, path)

    now_dt = datetime.now(timezone.utc)
    captured_at = now_dt.isoformat()

    live_meta = {
        "trip_id": trip_id,
        "captured_at": captured_at,
        "size_bytes": len(jpeg),
        "is_alert": is_alert,
        "is_manual": is_manual,
        "face_detected": face_detected,
        "perclos": perclos,
        "eye_ms": eye_ms
    }
    _write_json_atomic(
        os.path.join(CAMERA_DIR, f"{device_id}.meta.json"),
        live_meta
    )

    if is_alert or is_manual:
        _set_capture_command(device_id, False)

    archived_kind = None

    # 1. Lưu ngay lập tức mọi ảnh phát hiện buồn ngủ (DROWSINESS_ALERT)
    if is_alert:
        alert_path = os.path.join(CAMERA_DIR, f"{device_id}_alert.jpg")
        alert_tmp = alert_path + ".tmp"
        with open(alert_tmp, "wb") as af:
            af.write(jpeg)
        os.replace(alert_tmp, alert_path)

        _write_json_atomic(
            os.path.join(CAMERA_DIR, f"{device_id}_alert.meta.json"),
            {
                "trip_id": trip_id,
                "captured_at": captured_at,
                "size_bytes": len(jpeg),
                "perclos": perclos,
                "eye_ms": eye_ms
            }
        )
        _archive_camera_snapshot(
            device_id, jpeg, "DROWSINESS_ALERT", trip_id,
            captured_at, face_detected, perclos, eye_ms
        )
        archived_kind = "DROWSINESS_ALERT"
    elif is_manual:
        # 2. Lưu ảnh chụp theo yêu cầu kiểm tra của Admin (ADMIN_REQUEST)
        _archive_camera_snapshot(
            device_id, jpeg, "ADMIN_REQUEST", trip_id,
            captured_at, face_detected, perclos, eye_ms
        )
        archived_kind = "ADMIN_REQUEST"

    return jsonify(
        status="ok",
        uploaded=True,
        device_id=device_id,
        trip_id=trip_id,
        is_alert=is_alert,
        is_manual=is_manual,
        archived=archived_kind,
        size_bytes=len(jpeg),
        captured_at=captured_at,
        image_url=f"/api/camera/latest/{device_id}",
        alert_image_url=f"/api/camera/alert/{device_id}" if is_alert else None,
        view_url=f"/camera/{device_id}"
    ), 200

@app.get("/api/camera/latest/<device_id>")
@admin_api_required
def camera_latest(device_id):
    device_id = _safe_camera_device_id(device_id)
    if not device_id:
        return jsonify(status="error", reason="INVALID_DEVICE_ID"), 400

    path = os.path.join(CAMERA_DIR, f"{device_id}.jpg")
    if not os.path.isfile(path):
        return jsonify(status="ok", found=False, reason="NO_CAMERA_FRAME"), 404

    with open(path, "rb") as f:
        jpeg = f.read()

    return Response(
        jpeg,
        mimetype="image/jpeg",
        headers={
            "Cache-Control": "no-store, no-cache, must-revalidate, max-age=0",
            "Pragma": "no-cache"
        }
    )

@app.get("/api/camera/alert/<device_id>")
@admin_api_required
def camera_alert_latest(device_id):
    device_id = _safe_camera_device_id(device_id)
    if not device_id:
        return jsonify(status="error", reason="INVALID_DEVICE_ID"), 400

    alert_path = os.path.join(CAMERA_DIR, f"{device_id}_alert.jpg")
    if not os.path.isfile(alert_path):
        return jsonify(status="ok", found=False, reason="NO_ALERT_FRAME"), 404

    with open(alert_path, "rb") as f:
        jpeg = f.read()

    return Response(
        jpeg,
        mimetype="image/jpeg",
        headers={
            "Cache-Control": "no-store, no-cache, must-revalidate, max-age=0",
            "Pragma": "no-cache"
        }
    )

@app.get("/api/camera/history/<device_id>")
@admin_api_required
def camera_history_list(device_id):
    device_id = _safe_camera_device_id(device_id)
    if not device_id:
        return jsonify(status="error", reason="INVALID_DEVICE_ID"), 400

    index_path = os.path.join(CAMERA_HISTORY_DIR, device_id, "index.json")
    items = _read_json_safe(index_path)
    if not isinstance(items, list):
        items = []

    active_items = [x for x in items if isinstance(x, dict) and not x.get("deleted")]
    trash_items = [x for x in items if isinstance(x, dict) and x.get("deleted")]

    return jsonify(
        status="ok",
        device_id=device_id,
        count=len(active_items),
        snapshots=active_items,
        trash_count=len(trash_items),
        trash=trash_items
    ), 200

@app.get("/api/camera/history/<device_id>/<filename>")
@admin_api_required
def camera_history_image(device_id, filename):
    device_id = _safe_camera_device_id(device_id)
    filename = _safe_snapshot_filename(filename)
    if not device_id or not filename:
        return jsonify(status="error", reason="INVALID_PATH"), 400

    img_path = os.path.join(CAMERA_HISTORY_DIR, device_id, filename)
    if not os.path.isfile(img_path):
        return jsonify(status="ok", found=False, reason="SNAPSHOT_NOT_FOUND"), 404

    with open(img_path, "rb") as f:
        jpeg = f.read()

    return Response(
        jpeg,
        mimetype="image/jpeg",
        headers={"Cache-Control": "public, max-age=86400"}
    )

@app.delete("/api/camera/history/<device_id>/<filename>")
@admin_api_required
def camera_history_delete_one(device_id, filename):
    device_id = _safe_camera_device_id(device_id)
    filename = _safe_snapshot_filename(filename)
    if not device_id or not filename:
        return jsonify(status="error", reason="INVALID_PATH"), 400

    permanent = str(request.args.get("permanent", "0")).lower() in ("1", "true", "yes")
    dev_dir = os.path.join(CAMERA_HISTORY_DIR, device_id)
    index_path = os.path.join(dev_dir, "index.json")
    items = _read_json_safe(index_path)
    if not isinstance(items, list):
        items = []

    def _matches(it):
        return isinstance(it, dict) and (
            it.get("filename") == filename
            or str(it.get("image_url", "")).rstrip("/").endswith("/" + filename)
        )

    if permanent:
        img_path = os.path.join(dev_dir, filename)
        if os.path.isfile(img_path):
            try:
                os.remove(img_path)
            except OSError:
                pass
        new_items = [item for item in items if not _matches(item)]
    else:
        now_iso = datetime.now(timezone.utc).isoformat()
        new_items = []
        for item in items:
            if _matches(item):
                item["deleted"] = True
                item["deleted_at"] = now_iso
            if isinstance(item, dict):
                new_items.append(item)

    os.makedirs(dev_dir, exist_ok=True)
    _write_json_atomic(index_path, new_items)

    active_count = sum(1 for x in new_items if not x.get("deleted"))
    return jsonify(
        status="ok",
        deleted=True,
        permanent=permanent,
        filename=filename,
        count=active_count
    ), 200

@app.post("/api/camera/history/<device_id>/<filename>/restore")
@admin_api_required
def camera_history_restore_one(device_id, filename):
    device_id = _safe_camera_device_id(device_id)
    filename = _safe_snapshot_filename(filename)
    if not device_id or not filename:
        return jsonify(status="error", reason="INVALID_PATH"), 400

    dev_dir = os.path.join(CAMERA_HISTORY_DIR, device_id)
    index_path = os.path.join(dev_dir, "index.json")
    items = _read_json_safe(index_path)
    if not isinstance(items, list):
        items = []

    restored = False
    for item in items:
        if isinstance(item, dict) and (
            item.get("filename") == filename
            or str(item.get("image_url", "")).rstrip("/").endswith("/" + filename)
        ):
            item["deleted"] = False
            item.pop("deleted_at", None)
            restored = True

    os.makedirs(dev_dir, exist_ok=True)
    _write_json_atomic(index_path, items)

    return jsonify(status="ok", restored=restored, filename=filename), 200

@app.delete("/api/camera/history/<device_id>")
@admin_api_required
def camera_history_clear_all(device_id):
    device_id = _safe_camera_device_id(device_id)
    if not device_id:
        return jsonify(status="error", reason="INVALID_DEVICE_ID"), 400

    permanent = str(request.args.get("permanent", "0")).lower() in ("1", "true", "yes")
    scope = str(request.args.get("scope", "trash" if permanent else "active")).lower()

    dev_dir = os.path.join(CAMERA_HISTORY_DIR, device_id)
    index_path = os.path.join(dev_dir, "index.json")
    items = _read_json_safe(index_path)
    if not isinstance(items, list):
        items = []

    if permanent:
        kept = []
        for item in items:
            if not isinstance(item, dict):
                continue
            should_purge = (scope == "all") or bool(item.get("deleted"))
            if should_purge:
                fname = _safe_snapshot_filename(item.get("filename") or "")
                if fname:
                    p = os.path.join(dev_dir, fname)
                    if os.path.isfile(p):
                        try:
                            os.remove(p)
                        except OSError:
                            pass
            else:
                kept.append(item)
        if os.path.isdir(dev_dir):
            _write_json_atomic(index_path, kept)
        new_items = kept
    else:
        now_iso = datetime.now(timezone.utc).isoformat()
        for item in items:
            if isinstance(item, dict) and not item.get("deleted"):
                item["deleted"] = True
                item["deleted_at"] = now_iso
        if os.path.isdir(dev_dir):
            _write_json_atomic(index_path, items)
        new_items = items

    if not permanent or scope == "all":
        for cached in (f"{device_id}_alert.jpg", f"{device_id}_alert.meta.json"):
            p = os.path.join(CAMERA_DIR, cached)
            if os.path.isfile(p):
                try:
                    os.remove(p)
                except OSError:
                    pass

    active_count = sum(1 for x in new_items if not x.get("deleted"))
    return jsonify(status="ok", cleared=True, permanent=permanent, count=active_count), 200

@app.post("/api/camera/save/<device_id>")
@admin_api_required
def camera_manual_save(device_id):
    device_id = _safe_camera_device_id(device_id)
    if not device_id:
        return jsonify(status="error", reason="INVALID_DEVICE_ID"), 400

    path = os.path.join(CAMERA_DIR, f"{device_id}.jpg")
    if not os.path.isfile(path):
        return jsonify(status="error", reason="NO_LIVE_FRAME"), 404

    with open(path, "rb") as f:
        jpeg = f.read()

    meta = _read_json_safe(os.path.join(CAMERA_DIR, f"{device_id}.meta.json")) or {}
    entry = _archive_camera_snapshot(
        device_id=device_id,
        jpeg_bytes=jpeg,
        kind="ADMIN_REQUEST",
        trip_id=meta.get("trip_id") or 0,
        captured_at=datetime.now(timezone.utc).isoformat(),
        face=bool(meta.get("face_detected", False)),
        perclos=float(meta.get("perclos", 0.0) or 0.0),
        eye_ms=int(meta.get("eye_ms", 0) or 0)
    )
    return jsonify(status="ok", saved=True, snapshot=entry), 200

@app.get("/api/camera/status/<device_id>")
@admin_api_required
def camera_status(device_id):
    device_id = _safe_camera_device_id(device_id)
    if not device_id:
        return jsonify(status="error", reason="INVALID_DEVICE_ID"), 400

    meta = _read_json_safe(os.path.join(CAMERA_DIR, f"{device_id}.meta.json"))
    path = os.path.join(CAMERA_DIR, f"{device_id}.jpg")

    alert_meta = _read_json_safe(os.path.join(CAMERA_DIR, f"{device_id}_alert.meta.json"))
    alert_path = os.path.join(CAMERA_DIR, f"{device_id}_alert.jpg")
    has_alert = (alert_meta is not None) or os.path.isfile(alert_path)
    if has_alert and alert_meta is None:
        alert_meta = {
            "trip_id": None,
            "captured_at": datetime.fromtimestamp(
                os.path.getmtime(alert_path),
                tz=timezone.utc
            ).isoformat(),
            "size_bytes": os.path.getsize(alert_path)
        }

    index_path = os.path.join(CAMERA_HISTORY_DIR, device_id, "index.json")
    hist = _read_json_safe(index_path)
    history_count = sum(1 for x in hist if isinstance(x, dict) and not x.get("deleted")) if isinstance(hist, list) else 0
    capture_requested = _get_capture_command(device_id)

    if meta is None and not os.path.isfile(path):
        return jsonify(
            status="ok",
            found=False,
            device_id=device_id,
            capture_requested=capture_requested,
            history_count=history_count,
            alert_found=has_alert,
            alert_captured_at=alert_meta["captured_at"] if alert_meta else None,
            alert_trip_id=alert_meta["trip_id"] if alert_meta else None,
            alert_image_url=f"/api/camera/alert/{device_id}" if has_alert else None
        ), 200

    if meta is None:
        meta = {
            "trip_id": None,
            "captured_at": datetime.fromtimestamp(
                os.path.getmtime(path),
                tz=timezone.utc
            ).isoformat(),
            "size_bytes": os.path.getsize(path),
            "is_alert": False,
            "face_detected": False,
            "perclos": 0.0,
            "eye_ms": 0
        }

    return jsonify(
        status="ok",
        found=True,
        device_id=device_id,
        **meta,
        capture_requested=capture_requested,
        history_count=history_count,
        alert_found=has_alert,
        alert_captured_at=alert_meta["captured_at"] if alert_meta else None,
        alert_trip_id=alert_meta["trip_id"] if alert_meta else None,
        alert_image_url=f"/api/camera/alert/{device_id}" if has_alert else None,
        image_url=f"/api/camera/latest/{device_id}",
        view_url=f"/camera/{device_id}"
    ), 200

@app.get("/camera/<device_id>")
@admin_login_required
def camera_page(device_id):
    device_id = _safe_camera_device_id(device_id)
    if not device_id:
        return "Invalid device_id", 400

    return render_template("camera.html", device_id=device_id)


try:
    from admin_routes import create_admin_blueprint
except ImportError:
    from backend.admin_routes import create_admin_blueprint

app.register_blueprint(
    create_admin_blueprint(
        get_db_connection=get_db_connection,
        admin_login_required=admin_login_required,
        admin_api_required=admin_api_required,
        camera_history_dir=CAMERA_HISTORY_DIR,
        read_json_safe=_read_json_safe,
    )
)

try:
    from otp_routes import create_otp_blueprint
except ImportError:
    from backend.otp_routes import create_otp_blueprint

app.register_blueprint(
    create_otp_blueprint(
        get_db_connection=get_db_connection,
        admin_api_required=admin_api_required,
        write_access_log=write_access_log,
    )
)

try:
    from driver_routes import create_driver_blueprint
except ImportError:
    from backend.driver_routes import create_driver_blueprint

app.register_blueprint(
    create_driver_blueprint(
        get_db_connection=get_db_connection,
        secret_key=app.secret_key,
        camera_history_dir=CAMERA_HISTORY_DIR,
        read_json_safe=_read_json_safe,
    )
)

try:
    from web_auth_routes import create_web_auth_blueprint
except ImportError:
    from backend.web_auth_routes import create_web_auth_blueprint

app.register_blueprint(
    create_web_auth_blueprint(
        get_db_connection=get_db_connection,
        admin_api_required=admin_api_required,
    )
)


# ============================================================
# LOCAL RUN
# ============================================================

if __name__ == "__main__":

    app.run(
        host="0.0.0.0",
        port=8000
    )