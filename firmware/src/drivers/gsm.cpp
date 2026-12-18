#include <Arduino.h>

#include "drivers/gsm.h"
#include "config/pins.h"
#include "core/globals.h"

// ============================================================
// A7680C UART
// ============================================================

static HardwareSerial gsmSerial(2);

#define GSM_BAUD 115200

// ============================================================
// AZURE
// ============================================================

static const char *AZURE_BASE_URL =
    "https://smartfleet-api-dev-hdffarevhgdzbzbv.eastasia-01.azurewebsites.net";

static const char *AUTH_URL =
    "https://smartfleet-api-dev-hdffarevhgdzbzbv.eastasia-01.azurewebsites.net/api/auth/vehicle";

static const char *AUTH_CARD_URL =
    "https://smartfleet-api-dev-hdffarevhgdzbzbv.eastasia-01.azurewebsites.net/api/device/auth/card";

static const char *AUTH_OTP_URL =
    "https://smartfleet-api-dev-hdffarevhgdzbzbv.eastasia-01.azurewebsites.net/api/device/auth/otp";

static const char *START_TRIP_URL =
    "https://smartfleet-api-dev-hdffarevhgdzbzbv.eastasia-01.azurewebsites.net/api/trips/start";

static const char *GPS_URL =
    "https://smartfleet-api-dev-hdffarevhgdzbzbv.eastasia-01.azurewebsites.net/api/gps";

static const char *ACCESS_URL =
    "https://smartfleet-api-dev-hdffarevhgdzbzbv.eastasia-01.azurewebsites.net/api/access";

static const char *CAMERA_URL =
    "https://smartfleet-api-dev-hdffarevhgdzbzbv.eastasia-01.azurewebsites.net/api/camera/upload";

static const char *CAMERA_CMD_URL =
    "https://smartfleet-api-dev-hdffarevhgdzbzbv.eastasia-01.azurewebsites.net/api/camera/command/";

// ============================================================
// SMS
// ============================================================
//
// Thay bằng số điện thoại của bạn.
// Không cần thay đổi phần code SMS bên dưới.
//
// ============================================================

static const char *smsPhones[] =
{
    "+84xxxxxxxxx",
    "+84xxxxxxxxx"
};

static const int smsPhoneCount =
    sizeof(smsPhones) / sizeof(smsPhones[0]);

// ============================================================
// HTTP RESULT INTERNAL
// ============================================================

struct HTTPResult
{
    bool commandOK;
    bool actionReceived;

    int status;
    int dataLength;

    String actionResponse;
    String body;
    String error;
};

// ============================================================
// CLEAR GSM BUFFER
// ============================================================

static void clearGSMBuffer()
{
    while (gsmSerial.available() > 0)
    {
        gsmSerial.read();
    }
}

// ============================================================
// DRAIN GSM INPUT
// ============================================================

static void drainGSMInput(uint32_t quietMs = 200)
{
    uint32_t lastData = millis();

    while (millis() - lastData < quietMs)
    {
        while (gsmSerial.available() > 0)
        {
            char c = gsmSerial.read();

            Serial.write(c);

            lastData = millis();
        }

        delay(5);
    }
}

// ============================================================
// SEND AT COMMAND
// ============================================================

static bool sendATCommandInternal(
    const char *command,
    const char *expected,
    uint32_t timeoutMs,
    bool verbose)
{
    clearGSMBuffer();

    if (verbose)
    {
        Serial.println();
        Serial.print("[GSM TX] ");
        Serial.println(command);
    }

    gsmSerial.println(command);

    String response;
    response.reserve(128);

    uint32_t start = millis();

    while (millis() - start < timeoutMs)
    {
        while (gsmSerial.available() > 0)
        {
            char c = gsmSerial.read();

            if (c == '\0')
                continue;

            if (verbose)
            {
                Serial.write(c);
            }

            response += c;

            if (
                expected != nullptr &&
                strlen(expected) > 0 &&
                response.indexOf(expected) >= 0)
            {
                if (verbose)
                {
                    Serial.println();
                    Serial.print("[GSM] FOUND: ");
                    Serial.println(expected);
                }

                return true;
            }

            if (response.indexOf("ERROR") >= 0)
            {
                if (verbose)
                {
                    Serial.println();
                    Serial.println("[GSM] ERROR");
                }

                return false;
            }
        }

        delay(1);
    }

    if (
        expected == nullptr ||
        strlen(expected) == 0)
    {
        return true;
    }

    if (verbose)
    {
        Serial.println();
        Serial.println("[GSM] TIMEOUT");
    }

    return false;
}

bool sendATCommand(
    const char *command,
    const char *expected,
    uint32_t timeoutMs)
{
    return sendATCommandInternal(command, expected, timeoutMs, true);
}

static bool sendATCommandQuiet(
    const char *command,
    const char *expected,
    uint32_t timeoutMs)
{
    return sendATCommandInternal(command, expected, timeoutMs, false);
}

// ============================================================
// MODEM RESPONSIVE
// ============================================================

static bool ensureModemResponsive()
{
    for (int i = 1; i <= 3; i++)
    {
        Serial.print("[GSM] Modem check ");
        Serial.print(i);
        Serial.println("/3");

        if (
            sendATCommand(
                "AT",
                "OK",
                2000))
        {
            return true;
        }

        delay(500);
    }

    return false;
}

// ============================================================
// INIT GSM
// ============================================================

static bool cameraHttpSessionReady = false;
static bool tlsContextConfigured = false;

bool initGSM()
{
    cameraHttpSessionReady = false;
    tlsContextConfigured = false;
    Serial.println();
    Serial.println("================================");
    Serial.println(" GSM INITIALIZATION (115200)");
    Serial.println("================================");

    static bool gsmRxBufConfigured = false;
    if (!gsmRxBufConfigured)
    {
        gsmSerial.setRxBufferSize(2048);
        gsmRxBufConfigured = true;
    }

    // Nếu modem vẫn đang giữ 230400 từ phiên chạy trước (chưa ngắt nguồn), hạ sạch về 115200
    gsmSerial.begin(230400, SERIAL_8N1, GSM_RX_PIN, GSM_TX_PIN);
    delay(200);
    if (sendATCommandQuiet("AT", "OK", 400))
    {
        sendATCommandQuiet("AT+IPR=115200", "OK", 800);
        delay(80);
    }

    gsmSerial.updateBaudRate(GSM_BAUD);
    delay(1000);

    bool modemFound = false;
    for (int i = 1; i <= 10; i++)
    {
        Serial.print("[GSM] AT attempt: ");
        Serial.println(i);

        if (sendATCommand("AT", "OK", 1500))
        {
            modemFound = true;
            break;
        }
        delay(800);
    }

    if (!modemFound)
    {
        Serial.println("[GSM] MODEM NOT RESPONDING");
        return false;
    }

    Serial.println("[GSM] MODEM READY @ 115200 baud");

    sendATCommandQuiet("ATE0", "OK", 1500);
    sendATCommandQuiet("AT+CMGF=1", "OK", 1500);
    sendATCommandQuiet("AT+CSCS=\"GSM\"", "OK", 1500);

    return true;
}

// ============================================================
// TEST GSM
// ============================================================

bool testGSM()
{
    Serial.println();
    Serial.println("================================");
    Serial.println(" A7680C STATUS TEST");
    Serial.println("================================");

    if (
        !sendATCommand(
            "AT+CPIN?",
            "READY",
            3000))
    {
        Serial.println("[GSM] SIM NOT READY");
        return false;
    }

    if (
        !sendATCommand(
            "AT+CSQ",
            "+CSQ:",
            3000))
    {
        Serial.println("[GSM] CSQ FAILED");
        return false;
    }

    if (
        !sendATCommand(
            "AT+CEREG?",
            "+CEREG:",
            3000))
    {
        Serial.println("[GSM] CEREG FAILED");
        return false;
    }

    Serial.println();
    Serial.println("================================");
    Serial.println(" GSM TEST PASS");
    Serial.println("================================");

    return true;
}

// ============================================================
// CONNECT 4G
// ============================================================

bool connect4G()
{
    cameraHttpSessionReady = false;
    Serial.println();
    Serial.println("================================");
    Serial.println(" CONNECT 4G DATA");
    Serial.println("================================");

    if (
        !sendATCommand(
            "AT+CPIN?",
            "READY",
            5000))
    {
        Serial.println("[4G ERROR] SIM NOT READY");
        return false;
    }

    // --------------------------------------------------------
    // CHỜ ĐĂNG KÝ MẠNG (modem vừa cấp nguồn/reset cần 10-60 giây)
    // --------------------------------------------------------

    {
        bool registered = false;
        const uint32_t regStart = millis();
        int tries = 0;

        while (millis() - regStart < 60000)
        {
            // 1 = đăng ký mạng nhà, 5 = roaming
            if (sendATCommandQuiet("AT+CEREG?", "+CEREG: 0,1", 1000) ||
                sendATCommandQuiet("AT+CEREG?", "+CEREG: 0,5", 1000))
            {
                registered = true;
                break;
            }

            if (++tries % 5 == 0)
            {
                Serial.println("[4G] Waiting for network registration...");
            }

            delay(1000);
        }

        if (!registered)
        {
            // Không chặn hẳn: định dạng CEREG có thể khác (AT+CEREG=2). Vẫn thử CGATT.
            Serial.println("[4G WARN] No CEREG registration seen, trying CGATT anyway");
        }
    }

    // --------------------------------------------------------
    // PACKET ATTACH
    // --------------------------------------------------------

    if (
        !sendATCommand(
            "AT+CGATT=1",
            "OK",
            30000))
    {
        Serial.println("[4G ERROR] CGATT FAILED");
        return false;
    }

    // --------------------------------------------------------
    // OPEN NETWORK
    // --------------------------------------------------------

    clearGSMBuffer();

    Serial.println();
    Serial.println("[GSM TX] AT+NETOPEN");

    gsmSerial.println("AT+NETOPEN");

    String response;

    uint32_t start = millis();

    while (millis() - start < 15000)
    {
        while (gsmSerial.available() > 0)
        {
            char c = gsmSerial.read();

            Serial.write(c);
            response += c;
        }

        if (
            response.indexOf("+NETOPEN: 0") >= 0 ||
            response.indexOf("OK") >= 0)
        {
            break;
        }

        if (
            response.indexOf("Network is already opened") >= 0)
        {
            break;
        }

        delay(10);
    }

    // --------------------------------------------------------
    // VERIFY NETWORK
    // --------------------------------------------------------

    if (
        !sendATCommand(
            "AT+NETOPEN?",
            "+NETOPEN: 1",
            5000))
    {
        Serial.println("[4G ERROR] NETWORK NOT OPEN");
        return false;
    }

    Serial.println("[4G] NETWORK OPEN");

    // --------------------------------------------------------
    // IP ADDRESS
    // --------------------------------------------------------

    if (
        !sendATCommand(
            "AT+IPADDR",
            "+IPADDR:",
            5000))
    {
        Serial.println("[4G ERROR] NO IP ADDRESS");
        return false;
    }

    Serial.println();
    Serial.println("================================");
    Serial.println(" 4G DATA READY");
    Serial.println("================================");

    return true;
}

// ============================================================
// SHARED PERSISTENT HTTPS KEEP-ALIVE SESSION (GPS + AUTH + CAMERA)
// ============================================================

static void closeCameraHttpSession()
{
    sendATCommand(
        "AT+HTTPTERM",
        "",
        1500);

    cameraHttpSessionReady = false;
}

// Reset mềm modem A7680C (AT+CRESET), chờ sẵn sàng rồi mở lại 4G.
static bool recoverModem()
{
    Serial.println();
    Serial.println("[GSM] HTTP stack stuck -> soft reset modem (AT+CRESET)");

    cameraHttpSessionReady = false;
    tlsContextConfigured = false;

    clearGSMBuffer();
    gsmSerial.println("AT+CRESET");

    String urc;
    const uint32_t start = millis();
    while (millis() - start < 15000)
    {
        while (gsmSerial.available() > 0)
        {
            urc += (char)gsmSerial.read();
        }

        if (urc.indexOf("*ATREADY") >= 0 || urc.indexOf("PB DONE") >= 0)
        {
            break;
        }

        delay(20);
    }

    delay(1500);

    bool alive = false;
    for (int i = 1; i <= 8 && !alive; i++)
    {
        alive = sendATCommandQuiet("AT", "OK", 1500);
        if (!alive)
        {
            delay(500);
        }
    }

    if (!alive)
    {
        Serial.println("[GSM] Modem did not come back after CRESET");
        return false;
    }

    sendATCommandQuiet("ATE0", "OK", 1500);
    sendATCommandQuiet("AT+CMGF=1", "OK", 1500);
    sendATCommandQuiet("AT+CSCS=\"GSM\"", "OK", 1500);

    return connect4G();
}

static bool prepareHTTPSession()
{
    cameraHttpSessionReady = false;

    if (!ensureModemResponsive())
    {
        Serial.println("[HTTP ERROR] MODEM NOT READY");
        return false;
    }

    // Đóng session cũ nếu còn treo
    sendATCommand(
        "AT+HTTPTERM",
        "",
        1200);

    delay(80);

    // Pass 0: thử bình thường. Pass 1: sau khi reset mềm modem.
    for (int pass = 0; pass < 2; pass++)
    {
        for (int attempt = 1; attempt <= 3; attempt++)
        {
            if (
                sendATCommand(
                    "AT+HTTPINIT",
                    "OK",
                    3500))
            {
                return true;
            }

            sendATCommand(
                "AT+HTTPTERM",
                "",
                1200);

            delay(200);
        }

        // HTTP stack của modem bị kẹt (vd. ESP32 reset giữa lúc HTTPACTION
        // đang chạy, hoặc modem trả lỗi 7xx). Chỉ reset modem mới gỡ được.
        if (pass == 0 && !recoverModem())
        {
            break;
        }
    }

    Serial.println("[HTTP ERROR] HTTPINIT FAILED");

    return false;
}

// ============================================================
// CONFIGURE TLS (ONE-TIME SSL CONTEXT + ATTACH TO HTTP)
// ============================================================

static bool configureAzureHTTPS()
{
    // Chỉ cần nạp cấu hình SSL context 0 một lần cho A7680C,
    // tiết kiệm 4 lệnh AT mỗi khi mở lại HTTP session.
    if (!tlsContextConfigured)
    {
        if (
            !sendATCommand(
                "AT+CSSLCFG=\"sslversion\",0,4",
                "OK",
                3000))
        {
            Serial.println("[TLS ERROR] SSL VERSION");
            return false;
        }

        if (
            !sendATCommand(
                "AT+CSSLCFG=\"authmode\",0,0",
                "OK",
                3000))
        {
            Serial.println("[TLS ERROR] AUTH MODE");
            return false;
        }

        if (
            !sendATCommand(
                "AT+CSSLCFG=\"enableSNI\",0,1",
                "OK",
                3000))
        {
            Serial.println("[TLS ERROR] SNI");
            return false;
        }

        tlsContextConfigured = true;
    }

    // Gắn SSL context 0 vào phiên HTTP hiện tại
    if (
        !sendATCommand(
            "AT+HTTPPARA=\"SSLCFG\",0",
            "OK",
            3000))
    {
        Serial.println("[HTTPS ERROR] SSLCFG");
        tlsContextConfigured = false;
        return false;
    }

    return true;
}

static bool openCameraHttpSession()
{
    if (cameraHttpSessionReady)
        return true;

    if (!prepareHTTPSession())
        return false;

    if (!configureAzureHTTPS())
    {
        closeCameraHttpSession();
        return false;
    }

    cameraHttpSessionReady = true;
    return true;
}

// ============================================================
// PARSE HTTPACTION
// ============================================================

static bool parseHTTPAction(
    const String &response,
    int &status,
    int &dataLength)
{
    int pos =
        response.indexOf("+HTTPACTION:");

    if (pos < 0)
        return false;

    int comma1 =
        response.indexOf(',', pos);

    if (comma1 < 0)
        return false;

    int comma2 =
        response.indexOf(',', comma1 + 1);

    if (comma2 < 0)
        return false;

    int end =
        response.indexOf('\n', comma2 + 1);

    if (end < 0)
        end = response.length();

    String statusText =
        response.substring(
            comma1 + 1,
            comma2);

    String lengthText =
        response.substring(
            comma2 + 1,
            end);

    statusText.trim();
    lengthText.trim();

    status = statusText.toInt();
    dataLength = lengthText.toInt();

    return true;
}

// ============================================================
// WAIT HTTP ACTION
// ============================================================

static HTTPResult waitHTTPAction(
    uint32_t timeoutMs)
{
    HTTPResult result;

    result.commandOK = false;
    result.actionReceived = false;
    result.status = 0;
    result.dataLength = 0;
    result.actionResponse = "";
    result.body = "";
    result.error = "";

    String response;

    uint32_t start = millis();

    while (millis() - start < timeoutMs)
    {
        while (gsmSerial.available() > 0)
        {
            char c = gsmSerial.read();

            Serial.write(c);

            response += c;

            if (
                response.indexOf("\r\nOK\r\n") >= 0)
            {
                result.commandOK = true;
            }

            if (
                response.indexOf("*ATREADY") >= 0)
            {
                result.error =
                    "MODEM_RESTART_DURING_HTTPS";

                result.actionResponse = response;

                return result;
            }

            if (
                response.indexOf("+HTTPACTION:") >= 0)
            {
                int status = 0;
                int length = 0;

                // Wait until full line is received.
                delay(50);

                while (gsmSerial.available() > 0)
                {
                    char extra = gsmSerial.read();

                    Serial.write(extra);
                    response += extra;
                }

                if (
                    parseHTTPAction(
                        response,
                        status,
                        length))
                {
                    result.actionReceived = true;
                    result.status = status;
                    result.dataLength = length;
                    result.actionResponse = response;

                    return result;
                }
            }

            if (
                response.indexOf("ERROR") >= 0)
            {
                result.error =
                    "HTTPACTION_COMMAND_ERROR";

                result.actionResponse = response;

                return result;
            }
        }

        delay(2);
    }

    result.error = "HTTPACTION_TIMEOUT";
    result.actionResponse = response;

    return result;
}

// ============================================================
// HTTP READ
// ============================================================

static String readHTTPBody(
    int expectedLength)
{
    clearGSMBuffer();

    Serial.println();
    Serial.println("[HTTP] Reading response body...");

    if (expectedLength > 0)
    {
        gsmSerial.print("AT+HTTPREAD=0,");
        gsmSerial.println(expectedLength);
    }
    else
    {
        gsmSerial.println("AT+HTTPREAD=0,2048");
    }

    String response;

    uint32_t start = millis();

    while (millis() - start < 10000)
    {
        while (gsmSerial.available() > 0)
        {
            char c = gsmSerial.read();

            Serial.write(c);
            response += c;

            if (
                response.indexOf("\r\nOK\r\n") >= 0)
            {
                delay(50);

                while (gsmSerial.available() > 0)
                {
                    char extra = gsmSerial.read();

                    Serial.write(extra);
                    response += extra;
                }

                return response;
            }

            if (
                response.indexOf("\r\nERROR\r\n") >= 0)
            {
                return response;
            }
        }

        delay(2);
    }

    return response;
}

// ============================================================
// HTTP POST JSON (REUSES SHARED HTTPS KEEP-ALIVE SESSION)
// ============================================================

static HTTPResult httpPostJSONOnce(
    const String &url,
    const String &json)
{
    HTTPResult result;

    result.commandOK = false;
    result.actionReceived = false;
    result.status = 0;
    result.dataLength = 0;
    result.actionResponse = "";
    result.body = "";
    result.error = "";

    if (!openCameraHttpSession())
    {
        result.error = "HTTP_SESSION_FAILED";
        return result;
    }

    // --------------------------------------------------------
    // URL + CONTENT TYPE (RECONNECT ONCE IF SESSION STALE)
    // --------------------------------------------------------

    String urlCommand =
        "AT+HTTPPARA=\"URL\",\"" +
        url +
        "\"";

    if (
        !sendATCommand(urlCommand.c_str(), "OK", 2500) ||
        !sendATCommand("AT+HTTPPARA=\"CONTENT\",\"application/json\"", "OK", 2500))
    {
        closeCameraHttpSession();

        if (
            !openCameraHttpSession() ||
            !sendATCommand(urlCommand.c_str(), "OK", 3000) ||
            !sendATCommand("AT+HTTPPARA=\"CONTENT\",\"application/json\"", "OK", 3000))
        {
            result.error = "HTTP_URL_OR_CONTENT_FAILED";
            closeCameraHttpSession();
            return result;
        }
    }

    // --------------------------------------------------------
    // HTTP DATA
    // --------------------------------------------------------

    String dataCommand =
        "AT+HTTPDATA=" +
        String(json.length()) +
        ",10000";

    if (
        !sendATCommand(
            dataCommand.c_str(),
            "DOWNLOAD",
            3000))
    {
        result.error = "HTTPDATA_FAILED";
        closeCameraHttpSession();
        return result;
    }

    gsmSerial.print(json);

    // Wait for data OK.
    String dataResponse;
    uint32_t dataStart = millis();

    while (millis() - dataStart < 10000)
    {
        while (gsmSerial.available() > 0)
        {
            char c = gsmSerial.read();
            Serial.write(c);
            dataResponse += c;

            if (dataResponse.indexOf("\r\nOK\r\n") >= 0)
            {
                goto data_sent;
            }

            if (dataResponse.indexOf("ERROR") >= 0)
            {
                result.error = "HTTPDATA_SEND_ERROR";
                closeCameraHttpSession();
                return result;
            }
        }

        delay(2);
    }

    result.error = "HTTPDATA_SEND_TIMEOUT";
    closeCameraHttpSession();
    return result;

data_sent:

    // --------------------------------------------------------
    // POST
    // --------------------------------------------------------

    clearGSMBuffer();
    gsmSerial.println("AT+HTTPACTION=1");

    result = waitHTTPAction(25000);

    if (!result.actionReceived)
    {
        if (result.error.length() == 0)
        {
            result.error = "NO_HTTPACTION_RESPONSE";
        }
        closeCameraHttpSession();
        return result;
    }

    // --------------------------------------------------------
    // A76XX MODEM ERROR
    // --------------------------------------------------------

    if (result.status >= 700 && result.status <= 799)
    {
        result.error = "MODEM_HTTP_ERROR_" + String(result.status);
        closeCameraHttpSession();
        return result;
    }

    // --------------------------------------------------------
    // READ BODY & KEEP HTTPS SESSION ALIVE FOR NEXT FRAME / GPS
    // --------------------------------------------------------

    if (result.dataLength > 0)
    {
        result.body = readHTTPBody(result.dataLength);
    }

    if (result.status < 200 || result.status >= 300)
    {
        closeCameraHttpSession();
    }

    return result;
}

// Keep-alive TLS sessions are dropped by the server/NAT while idle (e.g. during
// the SMS send between the card request and the OTP verify). The modem then
// reports a 7xx socket error with no data. If the session was reused, the
// failed attempt already closed it, so retry once on a fresh connection.
static HTTPResult httpPostJSON(
    const String &url,
    const String &json)
{
    const bool sessionWasReused = cameraHttpSessionReady;

    HTTPResult result = httpPostJSONOnce(url, json);

    if (sessionWasReused &&
        result.actionReceived &&
        result.status >= 700 && result.status <= 799)
    {
        Serial.println("[HTTP] Stale keep-alive session, retrying on a fresh connection");
        delay(300);
        result = httpPostJSONOnce(url, json);
    }

    return result;
}

// ============================================================
// SIMPLE JSON HELPERS
// ============================================================

static String jsonObject(
    const String &json,
    const String &key)
{
    String pattern =
        "\"" + key + "\"";

    int p = json.indexOf(pattern);
    if (p < 0)
        return "";

    p = json.indexOf(':', p + pattern.length());
    if (p < 0)
        return "";

    p++;
    while (p < (int)json.length() &&
           (json[p] == ' ' || json[p] == '\r' ||
            json[p] == '\n' || json[p] == '\t'))
    {
        p++;
    }

    // A nullable nested object is valid JSON but means no object.
    if (json.substring(p).startsWith("null"))
        return "";

    if (p >= (int)json.length() || json[p] != '{')
        return "";

    const int start = p;
    int depth = 0;
    bool inString = false;
    bool escaped = false;

    for (; p < (int)json.length(); p++)
    {
        const char c = json[p];

        if (inString)
        {
            if (escaped)
            {
                escaped = false;
            }
            else if (c == '\\')
            {
                escaped = true;
            }
            else if (c == '\"')
            {
                inString = false;
            }
            continue;
        }

        if (c == '\"')
        {
            inString = true;
            continue;
        }

        if (c == '{')
            depth++;
        else if (c == '}')
        {
            depth--;
            if (depth == 0)
                return json.substring(start, p + 1);
        }
    }

    return "";
}

static String jsonString(
    const String &json,
    const String &key)
{
    String pattern =
        "\"" + key + "\"";

    int p =
        json.indexOf(pattern);

    if (p < 0)
        return "";

    p = json.indexOf(':', p);

    if (p < 0)
        return "";

    p++;

    while (
        p < (int)json.length() &&
        (
            json[p] == ' ' ||
            json[p] == '\r' ||
            json[p] == '\n'))
    {
        p++;
    }

    if (
        p >= (int)json.length() ||
        json[p] != '"')
    {
        return "";
    }

    p++;

    int end = p;

    while (end < (int)json.length())
    {
        if (
            json[end] == '"' &&
            json[end - 1] != '\\')
        {
            break;
        }

        end++;
    }

    if (end >= (int)json.length())
        return "";

    return json.substring(p, end);
}

static long jsonLong(
    const String &json,
    const String &key,
    long defaultValue = 0)
{
    String pattern =
        "\"" + key + "\"";

    int p =
        json.indexOf(pattern);

    if (p < 0)
        return defaultValue;

    p = json.indexOf(':', p);

    if (p < 0)
        return defaultValue;

    p++;

    while (
        p < (int)json.length() &&
        (
            json[p] == ' ' ||
            json[p] == '\r' ||
            json[p] == '\n'))
    {
        p++;
    }

    int end = p;

    while (
        end < (int)json.length() &&
        (
            isDigit(json[end]) ||
            json[end] == '-'))
    {
        end++;
    }

    String value =
        json.substring(p, end);

    value.trim();

    if (value.length() == 0)
        return defaultValue;

    return value.toInt();
}

static bool jsonBool(
    const String &json,
    const String &key,
    bool defaultValue = false)
{
    String pattern =
        "\"" + key + "\"";

    int p =
        json.indexOf(pattern);

    if (p < 0)
        return defaultValue;

    p = json.indexOf(':', p);

    if (p < 0)
        return defaultValue;

    String tail =
        json.substring(p + 1);

    tail.trim();

    if (tail.startsWith("true"))
        return true;

    if (tail.startsWith("false"))
        return false;

    return defaultValue;
}

// ============================================================
// VEHICLE AUTHENTICATION
// ============================================================

static VehicleAuthResult parseVehicleAuthHttp(const HTTPResult &http)
{
    VehicleAuthResult result;
    result.requestOK = false;
    result.granted = false;
    result.reason = "";
    result.driverCode = "";
    result.fullName = "";
    result.vehicleCode = "";
    result.hasTrip = false;
    result.tripId = 0;
    result.tripCode = "";
    result.tripStatus = "";
    result.destinationName = "";

    if (!http.actionReceived)
    {
        result.reason =
            http.error.length() > 0
                ? http.error
                : "HTTP_REQUEST_FAILED";

        return result;
    }

    if (
        http.status >= 700 &&
        http.status <= 799)
    {
        result.reason =
            "MODEM_HTTP_ERROR_" +
            String(http.status);

        return result;
    }

    // HTTP request reached Azure.
    result.requestOK = true;

    if (
        http.status < 200 ||
        http.status >= 300)
    {
        result.granted = false;

        String backendReason =
            jsonString(
                http.body,
                "reason");

        if (backendReason.length() > 0)
            result.reason = backendReason;
        else
            result.reason =
                "HTTP_" +
                String(http.status);

        return result;
    }

    result.granted =
        jsonBool(
            http.body,
            "granted",
            false);

    result.reason =
        jsonString(
            http.body,
            "reason");

    // Azure returns nested objects:
    // {"driver":{...}, "trip":{...}, "vehicle":{...}}
    const String driverObject =
        jsonObject(http.body, "driver");

    const String vehicleObject =
        jsonObject(http.body, "vehicle");

    const String tripObject =
        jsonObject(http.body, "trip");

    if (driverObject.length() > 0)
    {
        result.driverCode =
            jsonString(driverObject, "driver_code");

        result.fullName =
            jsonString(driverObject, "full_name");
    }

    if (vehicleObject.length() > 0)
    {
        result.vehicleCode =
            jsonString(vehicleObject, "vehicle_code");
    }

    if (tripObject.length() > 0)
    {
        result.tripId =
            jsonLong(tripObject, "id", 0);

        result.tripCode =
            jsonString(tripObject, "trip_code");

        result.tripStatus =
            jsonString(tripObject, "status");

        result.destinationName =
            jsonString(tripObject, "destination_name");

        result.hasTrip =
            result.tripId > 0;
    }
    else
    {
        result.hasTrip = false;
        result.tripId = 0;
    }

    if (
        result.reason.length() == 0 &&
        result.granted)
    {
        result.reason = "OK";
    }

    Serial.println();
    Serial.println("================================");

    if (result.granted)
    {
        Serial.println(" AUTH GRANTED");

        Serial.print(" DRIVER : ");
        Serial.println(result.driverCode);

        Serial.print(" NAME   : ");
        Serial.println(result.fullName);

        Serial.print(" VEHICLE: ");
        Serial.println(result.vehicleCode);

        if (result.hasTrip)
        {
            Serial.print(" TRIP   : ");
            Serial.println(result.tripCode);

            Serial.print(" STATUS : ");
            Serial.println(result.tripStatus);

            Serial.print(" DEST   : ");
            Serial.println(result.destinationName);
        }
        else
        {
            Serial.println(" TRIP   : NONE");
        }
    }
    else
    {
        Serial.println(" AUTH DENIED");

        Serial.print(" REASON : ");
        Serial.println(result.reason);
    }

    Serial.println("================================");

    return result;
}

VehicleAuthResult postVehicleAuth(
    const String &deviceId,
    const String &rfidUid,
    const String &pin)
{
    VehicleAuthResult result;

    result.requestOK = false;
    result.granted = false;
    result.reason = "";

    result.driverCode = "";
    result.fullName = "";
    result.vehicleCode = "";

    result.hasTrip = false;
    result.tripId = 0;
    result.tripCode = "";
    result.tripStatus = "";
    result.destinationName = "";

    Serial.println();
    Serial.println("================================");
    Serial.println(" AZURE VEHICLE AUTH");
    Serial.println("================================");

    Serial.print("DEVICE : ");
    Serial.println(deviceId);

    Serial.print("RFID   : ");
    Serial.println(rfidUid);

    if (
        deviceId.length() == 0 ||
        rfidUid.length() == 0 ||
        pin.length() == 0)
    {
        result.reason = "INVALID_ARGUMENT";
        return result;
    }

    String json = "{";

    json += "\"device_id\":\"";
    json += deviceId;
    json += "\",";

    json += "\"rfid_uid\":\"";
    json += rfidUid;
    json += "\",";

    json += "\"pin\":\"";
    json += pin;
    json += "\"";

    json += "}";

    Serial.print("[AUTH] Request length: ");
    Serial.println(json.length());

    HTTPResult http =
        httpPostJSON(
            AUTH_URL,
            json);

    return parseVehicleAuthHttp(http);
}

CardOtpRequestResult postCardRequestOtp(
    const String &deviceId,
    const String &rfidUid)
{
    CardOtpRequestResult result;
    result.requestOK = false;
    result.ok = false;
    result.reason = "";
    result.driverCode = "";
    result.driverName = "";
    result.deliveryChannel = "";
    result.smsFallback = false;
    result.smsPhone = "";
    result.smsMessage = "";
    result.expiresInSec = 180;

    Serial.println();
    Serial.println("================================");
    Serial.println(" AZURE CARD OTP REQUEST");
    Serial.println("================================");

    if (deviceId.length() == 0 || rfidUid.length() == 0)
    {
        result.reason = "INVALID_ARGUMENT";
        return result;
    }

    String json = "{";
    json += "\"device_id\":\"" + deviceId + "\",";
    json += "\"rfid_uid\":\"" + rfidUid + "\"";
    json += "}";

    HTTPResult http = httpPostJSON(AUTH_CARD_URL, json);
    if (!http.actionReceived)
    {
        result.reason = http.error.length() > 0 ? http.error : "HTTP_REQUEST_FAILED";
        return result;
    }
    if (http.status >= 700 && http.status <= 799)
    {
        result.reason = "MODEM_HTTP_ERROR_" + String(http.status);
        return result;
    }

    result.requestOK = true;
    if (http.status < 200 || http.status >= 300)
    {
        String r = jsonString(http.body, "reason");
        result.reason = r.length() > 0 ? r : ("HTTP_" + String(http.status));
        return result;
    }

    result.ok = jsonBool(http.body, "ok", false);
    result.reason = jsonString(http.body, "reason");
    result.driverCode = jsonString(http.body, "driver_code");
    result.driverName = jsonString(http.body, "driver_name");
    result.deliveryChannel = jsonString(http.body, "delivery_channel");
    result.smsFallback = jsonBool(http.body, "sms_fallback", false);
    result.smsPhone = jsonString(http.body, "sms_phone");
    result.smsMessage = jsonString(http.body, "sms_message");
    result.expiresInSec = (int)jsonLong(http.body, "expires_in_sec", 180);

    Serial.print("[OTP CARD] ok=");
    Serial.print(result.ok ? "true" : "false");
    Serial.print(" channel=");
    Serial.print(result.deliveryChannel);
    Serial.print(" reason=");
    Serial.println(result.reason);

    return result;
}

VehicleAuthResult postVehicleOtpAuth(
    const String &deviceId,
    const String &rfidUid,
    const String &otp)
{
    VehicleAuthResult result;
    result.requestOK = false;
    result.granted = false;
    result.reason = "";
    result.hasTrip = false;
    result.tripId = 0;

    Serial.println();
    Serial.println("================================");
    Serial.println(" AZURE OTP VERIFY");
    Serial.println("================================");

    if (deviceId.length() == 0 || rfidUid.length() == 0 || otp.length() == 0)
    {
        result.reason = "INVALID_ARGUMENT";
        return result;
    }

    String json = "{";
    json += "\"device_id\":\"" + deviceId + "\",";
    json += "\"rfid_uid\":\"" + rfidUid + "\",";
    json += "\"otp\":\"" + otp + "\"";
    json += "}";

    HTTPResult http = httpPostJSON(AUTH_OTP_URL, json);
    return parseVehicleAuthHttp(http);
}

// ============================================================
// START TRIP
// ============================================================

TripStartResult postStartTrip(
    const String &deviceId,
    long tripId)
{
    TripStartResult result;

    result.requestOK = false;
    result.started = false;
    result.alreadyStarted = false;
    result.reason = "";

    result.tripId = tripId;
    result.tripCode = "";
    result.tripStatus = "";
    result.originName = "";
    result.destinationName = "";
    result.startedAt = "";

    result.driverCode = "";
    result.fullName = "";

    result.vehicleCode = "";
    result.vehicleStatus = "";

    if (
        deviceId.length() == 0 ||
        tripId <= 0)
    {
        result.reason = "INVALID_ARGUMENT";
        return result;
    }

    Serial.println();
    Serial.println("================================");
    Serial.println(" START TRIP");
    Serial.println("================================");

    String json = "{";

    json += "\"device_id\":\"";
    json += deviceId;
    json += "\",";

    json += "\"trip_id\":";
    json += String(tripId);

    json += "}";

    HTTPResult http =
        httpPostJSON(
            START_TRIP_URL,
            json);

    if (!http.actionReceived)
    {
        result.reason =
            http.error.length() > 0
                ? http.error
                : "HTTP_REQUEST_FAILED";

        return result;
    }

    if (
        http.status >= 700 &&
        http.status <= 799)
    {
        result.reason =
            "MODEM_HTTP_ERROR_" +
            String(http.status);

        return result;
    }

    result.requestOK = true;

    if (
        http.status < 200 ||
        http.status >= 300)
    {
        result.reason =
            jsonString(
                http.body,
                "reason");

        if (result.reason.length() == 0)
        {
            result.reason =
                "HTTP_" +
                String(http.status);
        }

        return result;
    }

    result.started =
        jsonBool(
            http.body,
            "started",
            true);

    result.alreadyStarted =
        jsonBool(
            http.body,
            "already_started",
            false);

    result.reason =
        jsonString(
            http.body,
            "reason");

    // Backend /api/trips/start trả về các object lồng nhau:
    // {"trip": {...}, "driver": {...}, "vehicle": {...}}
    const String tripObj =
        jsonObject(http.body, "trip");
    const String driverObj =
        jsonObject(http.body, "driver");
    const String vehicleObj =
        jsonObject(http.body, "vehicle");

    if (tripObj.length() > 0)
    {
        result.tripId =
            jsonLong(tripObj, "id", tripId);
        result.tripCode =
            jsonString(tripObj, "trip_code");
        result.tripStatus =
            jsonString(tripObj, "status");
        result.originName =
            jsonString(tripObj, "origin_name");
        result.destinationName =
            jsonString(tripObj, "destination_name");
        result.startedAt =
            jsonString(tripObj, "started_at");
    }
    else
    {
        result.tripId =
            jsonLong(http.body, "trip_id", tripId);
        result.tripCode =
            jsonString(http.body, "trip_code");
        result.tripStatus =
            jsonString(http.body, "trip_status");
        result.originName =
            jsonString(http.body, "origin_name");
        result.destinationName =
            jsonString(http.body, "destination_name");
        result.startedAt =
            jsonString(http.body, "started_at");
    }

    if (driverObj.length() > 0)
    {
        result.driverCode =
            jsonString(driverObj, "driver_code");
        result.fullName =
            jsonString(driverObj, "full_name");
    }
    else
    {
        result.driverCode =
            jsonString(http.body, "driver_code");
        result.fullName =
            jsonString(http.body, "full_name");
    }

    if (vehicleObj.length() > 0)
    {
        result.vehicleCode =
            jsonString(vehicleObj, "vehicle_code");
        result.vehicleStatus =
            jsonString(vehicleObj, "status");
    }
    else
    {
        result.vehicleCode =
            jsonString(http.body, "vehicle_code");
        result.vehicleStatus =
            jsonString(http.body, "vehicle_status");
    }

    if (result.reason.length() == 0)
        result.reason = "OK";

    return result;
}

// ============================================================
// GPS LOCATION -> AZURE
// ============================================================

GPSUploadResult postGPSLocation(
    const String &deviceId,
    long tripId,
    double latitude,
    double longitude,
    double speedKmh,
    uint32_t satellites)
{
    GPSUploadResult result;

    result.requestOK = false;
    result.saved = false;
    result.reason = "";
    result.gpsLogId = 0;
    result.captureRequested = false;

    if (deviceId.length() == 0)
    {
        result.reason =
            "INVALID_DEVICE_ID";

        return result;
    }

    if (tripId <= 0)
    {
        result.reason =
            "INVALID_TRIP_ID";

        return result;
    }

    if (
        latitude < -90.0 ||
        latitude > 90.0)
    {
        result.reason =
            "INVALID_LATITUDE";

        return result;
    }

    if (
        longitude < -180.0 ||
        longitude > 180.0)
    {
        result.reason =
            "INVALID_LONGITUDE";

        return result;
    }

    if (speedKmh < 0)
        speedKmh = 0;

    String json = "{";

    json += "\"device_id\":\"";
    json += deviceId;
    json += "\",";

    json += "\"trip_id\":";
    json += String(tripId);
    json += ",";

    json += "\"latitude\":";
    json += String(latitude, 6);
    json += ",";

    json += "\"longitude\":";
    json += String(longitude, 6);
    json += ",";

    json += "\"speed_kmh\":";
    json += String(speedKmh, 2);
    json += ",";

    json += "\"satellites\":";
    json += String(satellites);

    json += "}";

    Serial.println();
    Serial.println("================================");
    Serial.println(" AZURE GPS UPLOAD");
    Serial.println("================================");

    HTTPResult http =
        httpPostJSON(
            GPS_URL,
            json);

    if (!http.actionReceived)
    {
        result.reason =
            http.error.length() > 0
                ? http.error
                : "HTTP_REQUEST_FAILED";

        return result;
    }

    if (
        http.status >= 700 &&
        http.status <= 799)
    {
        result.reason =
            "MODEM_HTTP_ERROR_" +
            String(http.status);

        return result;
    }

    result.requestOK = true;

    if (
        http.status < 200 ||
        http.status >= 300)
    {
        result.reason =
            jsonString(
                http.body,
                "reason");

        if (result.reason.length() == 0)
        {
            result.reason =
                "HTTP_" +
                String(http.status);
        }

        return result;
    }

    result.saved =
        jsonBool(
            http.body,
            "saved",
            true);

    const String gpsLogObj = jsonObject(http.body, "gps_log");
    result.gpsLogId =
        gpsLogObj.length() > 0
            ? jsonLong(gpsLogObj, "id", 0)
            : jsonLong(http.body, "gps_log_id", 0);

    result.captureRequested =
        jsonBool(http.body, "capture_requested", false);

    result.reason =
        jsonString(
            http.body,
            "reason");

    if (result.reason.length() == 0)
        result.reason = "OK";

    return result;
}

// ============================================================
// ACCESS EVENT
// ============================================================

bool postAccessEvent(
    const String &deviceId,
    const String &event,
    const String &userId,
    const String &rfidUid,
    double latitude,
    double longitude)
{
    String json = "{";

    json += "\"device_id\":\"";
    json += deviceId;
    json += "\",";

    json += "\"event\":\"";
    json += event;
    json += "\",";

    json += "\"user_id\":\"";
    json += userId;
    json += "\",";

    json += "\"rfid_uid\":\"";
    json += rfidUid;
    json += "\",";

    json += "\"latitude\":";
    json += String(latitude, 6);
    json += ",";

    json += "\"longitude\":";
    json += String(longitude, 6);

    json += "}";

    HTTPResult http =
        httpPostJSON(
            ACCESS_URL,
            json);

    if (!http.actionReceived)
        return false;

    return (
        http.status >= 200 &&
        http.status < 300);
}

// ============================================================
// SEND SMS
// ============================================================

bool sendSMS(
    const char *phone,
    const String &message)
{
    Serial.println();
    Serial.println("================================");
    Serial.println(" SEND SMS");
    Serial.println("================================");

    if (
        phone == nullptr ||
        strlen(phone) == 0)
    {
        return false;
    }

    if (
        !sendATCommand(
            "AT",
            "OK",
            2000))
    {
        Serial.println("[SMS] MODEM NOT READY");
        return false;
    }

    if (
        !sendATCommand(
            "AT+CMGF=1",
            "OK",
            2000))
    {
        Serial.println("[SMS] TEXT MODE FAILED");
        return false;
    }

    clearGSMBuffer();

    Serial.print("[SMS] TO: ");
    Serial.println(phone);

    gsmSerial.print(
        "AT+CMGS=\"");

    gsmSerial.print(phone);

    gsmSerial.println("\"");

    String response;

    uint32_t start = millis();

    bool promptReady = false;

    while (millis() - start < 5000)
    {
        while (gsmSerial.available() > 0)
        {
            char c = gsmSerial.read();

            Serial.write(c);

            response += c;

            if (c == '>')
            {
                promptReady = true;
                break;
            }

            if (
                response.indexOf("ERROR") >= 0)
            {
                return false;
            }
        }

        if (promptReady)
            break;

        delay(10);
    }

    if (!promptReady)
    {
        Serial.println("[SMS] NO > PROMPT");
        return false;
    }

    gsmSerial.print(message);

    delay(200);

    // CTRL+Z
    gsmSerial.write(26);

    response = "";

    start = millis();

    while (millis() - start < 20000)
    {
        while (gsmSerial.available() > 0)
        {
            char c = gsmSerial.read();

            Serial.write(c);

            response += c;

            if (
                response.indexOf("+CMGS:") >= 0 &&
                response.indexOf("OK") >= 0)
            {
                Serial.println();
                Serial.println("[SMS] SEND SUCCESS");

                return true;
            }

            if (
                response.indexOf("ERROR") >= 0)
            {
                Serial.println();
                Serial.println("[SMS] SEND ERROR");

                return false;
            }
        }

        delay(20);
    }

    Serial.println("[SMS] SEND TIMEOUT");

    return false;
}

// ============================================================
// CREATE GPS SMS MESSAGE
// ============================================================

String createGPSMessage()
{
    String message;

    message += "CANH BAO\n";

    if (gpsValid)
    {
        message += "Vi tri hien tai:\n";

        message += "Lat: ";
        message += String(
            gpsLat,
            6);

        message += "\nLng: ";
        message += String(
            gpsLng,
            6);

        message += "\n";
    }
    else
    {
        message +=
            "Khong lay duoc vi tri GPS.";
    }

    return message;
}

// ============================================================
// SEND GPS SMS
// ============================================================

bool sendGPSSMS(
    const char *phone)
{
    if (!gpsValid)
    {
        Serial.println("[SMS] GPS INVALID");
        return false;
    }

    String message =
        createGPSMessage();

    return sendSMS(
        phone,
        message);
}

// ============================================================
// SEND GPS TO ALL PHONES
// ============================================================

bool sendGPSToAllPhones()
{
    if (!gpsValid)
    {
        Serial.println("[SMS] GPS NOT READY");
        return false;
    }

    String message =
        createGPSMessage();

    int successCount = 0;

    for (
        int i = 0;
        i < smsPhoneCount;
        i++)
    {
        // Ignore placeholder phone entries.
        if (
            String(smsPhones[i])
                .indexOf("x") >= 0)
        {
            continue;
        }

        if (
            sendSMS(
                smsPhones[i],
                message))
        {
            successCount++;
        }

        delay(3000);
    }

    return (
        successCount ==
        smsPhoneCount);
}

// ============================================================
// CAMERA JPEG UPLOAD - FAST / REUSED HTTP SESSION
// ============================================================
//
// The original implementation called HTTPTERM after every JPEG.
// That forces A7680C to create a new HTTP/TLS session for every
// frame and adds several seconds of latency.
//
// FAST mode keeps the HTTP context alive between successful
// camera frames. If another feature (GPS/auth/trip) has closed
// the context, the first camera command will fail and this code
// automatically rebuilds the session once.
// ============================================================

// ============================================================
// CAMERA REQUEST CONFIG (USES SHARED HTTPS KEEP-ALIVE SESSION)
// ============================================================

static bool configureCameraRequest(
    const String &deviceId,
    long tripId,
    bool isDrowsyAlert,
    bool faceDetected,
    float perclosPct,
    uint32_t eyeClosedMs,
    bool isAdminManual)
{
    String url =
        String(CAMERA_URL) +
        "?device_id=" +
        deviceId +
        "&trip_id=" +
        String(tripId) +
        "&face=" +
        String(faceDetected ? 1 : 0) +
        "&perclos=" +
        String(perclosPct, 1) +
        "&eye_ms=" +
        String(eyeClosedMs);

    if (isDrowsyAlert)
    {
        url += "&alert=1";
    }
    if (isAdminManual)
    {
        url += "&manual=1";
    }

    String urlCommand =
        "AT+HTTPPARA=\"URL\",\"" +
        url +
        "\"";

    if (!sendATCommandQuiet(
            urlCommand.c_str(),
            "OK",
            2000))
    {
        return false;
    }

    if (!sendATCommandQuiet(
            "AT+HTTPPARA=\"CONTENT\",\"image/jpeg\"",
            "OK",
            2000))
    {
        return false;
    }

    return true;
}

CameraUploadResult postCameraImage(
    const String &deviceId,
    long tripId,
    const uint8_t *jpegData,
    size_t jpegLength,
    bool isDrowsyAlert,
    bool faceDetected,
    float perclosPct,
    uint32_t eyeClosedMs,
    bool isAdminManual)
{
    CameraUploadResult result;

    result.requestOK = false;
    result.uploaded = false;
    result.httpStatus = 0;
    result.reason = "";

    if (
        deviceId.length() == 0 ||
        tripId <= 0 ||
        jpegData == nullptr ||
        jpegLength == 0)
    {
        result.reason = "INVALID_ARGUMENT";
        return result;
    }

    const uint32_t uploadStartedAt = millis();

    if (!openCameraHttpSession())
    {
        result.reason = "HTTP_SESSION_FAILED";
        return result;
    }

    if (!configureCameraRequest(
            deviceId,
            tripId,
            isDrowsyAlert,
            faceDetected,
            perclosPct,
            eyeClosedMs,
            isAdminManual))
    {
        closeCameraHttpSession();

        if (
            !openCameraHttpSession() ||
            !configureCameraRequest(
                deviceId,
                tripId,
                isDrowsyAlert,
                faceDetected,
                perclosPct,
                eyeClosedMs,
                isAdminManual))
        {
            result.reason = "HTTP_CONFIG_FAILED";
            closeCameraHttpSession();
            return result;
        }
    }

    String dataCommand =
        "AT+HTTPDATA=" +
        String(jpegLength) +
        ",10000";

    if (!sendATCommandQuiet(
            dataCommand.c_str(),
            "DOWNLOAD",
            2000))
    {
        result.reason = "HTTPDATA_FAILED";
        closeCameraHttpSession();
        return result;
    }

    const size_t bytesSent =
        gsmSerial.write(jpegData, jpegLength);

    if (bytesSent != jpegLength)
    {
        result.reason = "UART_WRITE_INCOMPLETE";
        closeCameraHttpSession();
        return result;
    }

    String response;
    response.reserve(64);

    uint32_t start = millis();
    bool dataOK = false;

    while (millis() - start < 10000)
    {
        while (gsmSerial.available() > 0)
        {
            char c = gsmSerial.read();
            response += c;

            if (response.indexOf("\r\nOK\r\n") >= 0)
            {
                dataOK = true;
                break;
            }

            if (response.indexOf("ERROR") >= 0)
                break;

            if (response.length() > 192)
                response.remove(0, 96);
        }

        if (dataOK || response.indexOf("ERROR") >= 0)
            break;

        delay(1);
    }

    if (!dataOK)
    {
        result.reason = "CAMERA_DATA_SEND_FAILED";
        closeCameraHttpSession();
        return result;
    }

    clearGSMBuffer();
    gsmSerial.println("AT+HTTPACTION=1");

    // Chờ kết quả HTTPACTION nhanh gọn, không nhại ra Serial để tiết kiệm thời gian
    HTTPResult http;
    http.actionReceived = false;
    http.status = 0;
    http.dataLength = 0;

    String actResp;
    actResp.reserve(96);
    uint32_t actStart = millis();

    while (millis() - actStart < 20000)
    {
        while (gsmSerial.available() > 0)
        {
            char c = gsmSerial.read();
            actResp += c;

            if (actResp.indexOf("*ATREADY") >= 0)
            {
                http.error = "MODEM_RESTART";
                goto action_done;
            }

            if (actResp.indexOf("+HTTPACTION:") >= 0)
            {
                delay(15);
                while (gsmSerial.available() > 0)
                {
                    actResp += (char)gsmSerial.read();
                }

                int st = 0;
                int len = 0;
                if (parseHTTPAction(actResp, st, len))
                {
                    http.actionReceived = true;
                    http.status = st;
                    http.dataLength = len;
                    goto action_done;
                }
            }

            if (actResp.indexOf("ERROR") >= 0)
            {
                http.error = "HTTPACTION_ERROR";
                goto action_done;
            }
        }
        delay(1);
    }
    http.error = "HTTPACTION_TIMEOUT";

action_done:
    result.httpStatus = http.status;

    if (!http.actionReceived)
    {
        result.reason =
            http.error.length() > 0 ? http.error : "HTTP_REQUEST_FAILED";
        closeCameraHttpSession();
        return result;
    }

    if (http.status >= 700 && http.status <= 799)
    {
        result.reason = "MODEM_HTTP_ERROR_" + String(http.status);
        closeCameraHttpSession();
        return result;
    }

    result.requestOK = true;

    if (http.status >= 200 && http.status < 300)
    {
        result.uploaded = true;
        result.reason = "OK";
    }
    else
    {
        result.uploaded = false;
        result.reason = "HTTP_" + String(http.status);
        closeCameraHttpSession();
    }

    Serial.printf(
        "[CAM 4G] %uB -> HTTP %d in %lums (%s face=%d P=%.0f%%)\n",
        (unsigned)jpegLength,
        result.httpStatus,
        (unsigned long)(millis() - uploadStartedAt),
        isDrowsyAlert ? "DROWSY_ALERT" : (isAdminManual ? "ADMIN_REQ" : "SNAP"),
        faceDetected ? 1 : 0,
        perclosPct
    );

    return result;
}

// ============================================================
// CHECK ADMIN ON-DEMAND CAPTURE REQUEST (GET /api/camera/command/<id>)
// ============================================================

bool checkCameraCaptureCommand(
    const String &deviceId)
{
    if (deviceId.length() == 0)
    {
        return false;
    }

    if (!openCameraHttpSession())
    {
        return false;
    }

    String urlCommand =
        "AT+HTTPPARA=\"URL\",\"" +
        String(CAMERA_CMD_URL) +
        deviceId +
        "\"";

    if (!sendATCommandQuiet(urlCommand.c_str(), "OK", 2000))
    {
        closeCameraHttpSession();
        if (
            !openCameraHttpSession() ||
            !sendATCommandQuiet(urlCommand.c_str(), "OK", 2500))
        {
            closeCameraHttpSession();
            return false;
        }
    }

    clearGSMBuffer();
    gsmSerial.println("AT+HTTPACTION=0"); // HTTP GET siêu nhẹ

    HTTPResult http;
    http.actionReceived = false;
    http.status = 0;
    http.dataLength = 0;

    String actResp;
    actResp.reserve(96);
    uint32_t actStart = millis();

    while (millis() - actStart < 12000)
    {
        while (gsmSerial.available() > 0)
        {
            actResp += (char)gsmSerial.read();

            if (actResp.indexOf("+HTTPACTION:") >= 0)
            {
                delay(15);
                while (gsmSerial.available() > 0)
                {
                    actResp += (char)gsmSerial.read();
                }

                int st = 0;
                int len = 0;
                if (parseHTTPAction(actResp, st, len))
                {
                    http.actionReceived = true;
                    http.status = st;
                    http.dataLength = len;
                    goto cmd_done;
                }
            }

            if (actResp.indexOf("ERROR") >= 0)
            {
                goto cmd_done;
            }
        }
        delay(2);
    }

cmd_done:
    if (!http.actionReceived || http.status < 200 || http.status >= 300)
    {
        if (!http.actionReceived || http.status >= 700)
        {
            closeCameraHttpSession();
        }
        return false;
    }

    if (http.dataLength <= 0)
    {
        return false;
    }

    String body = readHTTPBody(http.dataLength);
    return jsonBool(body, "capture_requested", false);
}

