/*
 * ============================================================================
 *  POWER OUTAGE MONITOR  —  ESP32 firmware  (EMAIL edition)
 * ============================================================================
 *  Detects loss of mains power, logs the exact outage window to flash, and
 *  emails you a simple summary the moment the power (and Wi-Fi) come back.
 *
 *  WHY EMAIL ARRIVES *AFTER* THE OUTAGE:
 *    Email needs internet, and your home router dies with the power. So the
 *    device rides out the outage on its LiPo, records precise start/stop times,
 *    then sends ONE short email as soon as Wi-Fi reconnects:
 *        "Power restored — out for 1h 37m (03:08 -> 04:45)"
 *    (A best-effort "power out" email is also attempted at the moment of loss;
 *     it only lands if your router happens to be on a UPS.)
 *
 *  HOW DETECTION WORKS (no mains wiring):
 *    Plug a 5V USB wall charger into the outlet you're monitoring. That 5V
 *    (a) tops up the LiPo via a TP4056 board, and (b) is sensed on a GPIO
 *    through a divider -> HIGH = mains present, LOW = outage. Nothing you build
 *    ever touches line voltage; the sealed charger is the only thing on mains.
 *
 *  Boards: ESP32-C3 Super Mini or XIAO ESP32-S3 (set PIN MAP below).
 *  Core:   ESP32 Arduino core 3.x
 *  Library: "ESP Mail Client" by Mobizt (install via Library Manager).
 *
 *  GMAIL SETUP (one-time):
 *    1. Turn on 2-Step Verification on the sending Google account.
 *    2. Create an "App Password" (Google Account -> Security -> App passwords).
 *    3. Put that 16-char app password in SENDER_APP_PASSWORD below — NOT your
 *       normal account password.
 * ============================================================================
 */

#include <WiFi.h>
#include <WebServer.h>
#include <LittleFS.h>
#include <time.h>
#include <ESP_Mail_Client.h>

// ==========================  USER CONFIG  ===================================
// --- Email accounts ---
const char* SENDER_EMAIL        = "youraccount@gmail.com";   // the account that sends
const char* SENDER_APP_PASSWORD = "abcd efgh ijkl mnop";     // Gmail App Password
const char* RECIPIENT_EMAIL     = "youraccount@gmail.com";   // where alerts go (can be same)
const char* SMTP_HOST           = "smtp.gmail.com";
const uint16_t SMTP_PORT        = 465;                        // SSL

// --- Home Wi-Fi ---
const char* WIFI_SSID = "YourSSID";
const char* WIFI_PASS = "YourPassword";

// --- Time (Utah = Mountain, DST handled automatically) ---
const char* NTP_SERVER = "pool.ntp.org";
const char* TZ_INFO    = "MST7MDT,M3.2.0,M11.1.0";

// --- Outage detection tuning ---
const uint32_t DEBOUNCE_MS = 3000;   // mains must be gone this long before it counts (ignores flicker)
const uint32_t MIN_LOG_S   = 5;      // ignore outages shorter than this

// ==========================  PIN MAP  =======================================
// ---- ESP32-C3 Super Mini ----
#define SENSE_PIN      3     // reads charger 5V through a divider
#define STATUS_LED     8     // onboard LED (active LOW on most C3 minis)
#define LED_ACTIVE_LOW 1

// ---- XIAO ESP32-S3 (uncomment, comment C3 block above) ----
// #define SENSE_PIN      2
// #define STATUS_LED     21
// #define LED_ACTIVE_LOW 1

// ==========================  INTERNALS  =====================================
WebServer server(80);
SMTPSession smtp;

const char* CSV_PATH   = "/outages.csv";
const char* STATE_PATH = "/state.json";   // remembers an OPEN outage across a reset

enum PowerState { POWER_OK, POWER_OUT };
PowerState state = POWER_OK;

time_t   outageStart = 0;
bool     rawPresent = true, stablePresent = true;
uint32_t lastChangeMs = 0, lastNtpMs = 0;

// ---------------------------------------------------------------------------
void led(bool on) {
#if LED_ACTIVE_LOW
  digitalWrite(STATUS_LED, on ? LOW : HIGH);
#else
  digitalWrite(STATUS_LED, on ? HIGH : LOW);
#endif
}

String isoTime(time_t t) {
  struct tm tm; localtime_r(&t, &tm);
  char buf[25]; strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
  return String(buf);
}
String clockOnly(time_t t) {
  struct tm tm; localtime_r(&t, &tm);
  char buf[9]; strftime(buf, sizeof(buf), "%H:%M", &tm);
  return String(buf);
}
String humanDuration(long s) {
  long h = s/3600; s%=3600; long m = s/60, sec = s%60;
  char buf[32];
  if (h) snprintf(buf,sizeof(buf),"%ldh %ldm",h,m);
  else if (m) snprintf(buf,sizeof(buf),"%ldm %lds",m,sec);
  else snprintf(buf,sizeof(buf),"%lds",sec);
  return String(buf);
}

// ------------------------  Email  ------------------------------------------
bool sendEmail(const String& subject, const String& body) {
  if (WiFi.status() != WL_CONNECTED) return false;   // offline -> skip (deferred model)

  Session_Config config;
  config.server.host_name = SMTP_HOST;
  config.server.port      = SMTP_PORT;
  config.login.email      = SENDER_EMAIL;
  config.login.password   = SENDER_APP_PASSWORD;
  config.login.user_domain = "";
  config.time.ntp_server  = NTP_SERVER;   // TLS needs a valid clock
  config.time.gmt_offset  = -7;
  config.time.day_light_offset = 1;

  SMTP_Message message;
  message.sender.name  = "Outage Monitor";
  message.sender.email = SENDER_EMAIL;
  message.subject      = subject;
  message.addRecipient("me", RECIPIENT_EMAIL);
  message.text.content = body;

  if (!smtp.connect(&config)) return false;
  bool ok = MailClient.sendMail(&smtp, &message);
  smtp.closeSession();
  return ok;
}

// ------------------------  Persistence  ------------------------------------
void saveOpenOutage(time_t start) {
  File f = LittleFS.open(STATE_PATH, "w");
  if (f) { f.printf("{\"start\":%ld}", (long)start); f.close(); }
}
void clearOpenOutage() { if (LittleFS.exists(STATE_PATH)) LittleFS.remove(STATE_PATH); }

void recoverState() {
  if (!LittleFS.exists(STATE_PATH)) return;
  File f = LittleFS.open(STATE_PATH, "r");
  String s = f.readString(); f.close();
  int i = s.indexOf(':');
  if (i >= 0) {
    outageStart = (time_t)s.substring(i+1, s.indexOf('}')).toInt();
    if (outageStart > 0) { state = POWER_OUT; Serial.println("Recovered open outage from flash"); }
  }
}

void appendLog(time_t start, time_t end) {
  bool newFile = !LittleFS.exists(CSV_PATH);
  File f = LittleFS.open(CSV_PATH, "a");
  if (!f) return;
  if (newFile) f.println("start_iso,end_iso,start_epoch,end_epoch,duration_s");
  f.printf("%s,%s,%ld,%ld,%ld\n", isoTime(start).c_str(), isoTime(end).c_str(),
           (long)start, (long)end, (long)(end-start));
  f.close();
}

// ------------------------  Web log server  ---------------------------------
void handleRoot() {
  String h = "<h2>Power Outage Monitor</h2>";
  h += "<p>Status: " + String(state==POWER_OUT ? "<b>OUTAGE IN PROGRESS</b>" : "power OK") + "</p>";
  h += "<p>Time now: " + isoTime(time(nullptr)) + "</p>";
  h += "<p><a href='/log'>Download outage log (CSV)</a></p>";
  server.send(200, "text/html", h);
}
void handleLog() {
  if (!LittleFS.exists(CSV_PATH)) { server.send(200,"text/plain","no outages logged yet"); return; }
  File f = LittleFS.open(CSV_PATH, "r");
  server.streamFile(f, "text/csv"); f.close();
}

// ------------------------  Wi-Fi + time  -----------------------------------
void connectWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t t0 = millis();
  while (WiFi.status()!=WL_CONNECTED && millis()-t0 < 12000) delay(200);
}
void syncTime() {
  if (WiFi.status()!=WL_CONNECTED) return;
  configTzTime(TZ_INFO, NTP_SERVER);
  struct tm tm; getLocalTime(&tm, 8000);
  lastNtpMs = millis();
}

// ==========================  SETUP  =========================================
void setup() {
  Serial.begin(115200);
  pinMode(STATUS_LED, OUTPUT); led(false);
  pinMode(SENSE_PIN, INPUT);

  LittleFS.begin(true);
  recoverState();

  connectWifi();
  syncTime();
  MailClient.networkReconnect(true);

  server.on("/", handleRoot);
  server.on("/log", handleLog);
  server.begin();

  rawPresent = stablePresent = digitalRead(SENSE_PIN);
  Serial.printf("Boot complete. Mains %s.\n", stablePresent ? "present" : "ABSENT");
}

// ==========================  LOOP  ==========================================
void loop() {
  server.handleClient();

  bool now = digitalRead(SENSE_PIN);
  if (now != rawPresent) { rawPresent = now; lastChangeMs = millis(); }

  if (rawPresent != stablePresent && millis()-lastChangeMs > DEBOUNCE_MS) {
    stablePresent = rawPresent;

    if (!stablePresent && state == POWER_OK) {
      // -------- OUTAGE STARTS --------
      outageStart = time(nullptr);
      state = POWER_OUT;
      saveOpenOutage(outageStart);
      Serial.println("*** POWER OUT ***");
      // best-effort immediate email (only sends if router is on a UPS)
      sendEmail("Power OUT", "Power went out at " + isoTime(outageStart) + ".");
    }
    else if (stablePresent && state == POWER_OUT) {
      // -------- POWER RESTORED --------
      time_t end = time(nullptr);
      long dur = (long)(end - outageStart);
      state = POWER_OK;
      clearOpenOutage();
      if (dur >= (long)MIN_LOG_S) {
        appendLog(outageStart, end);
        Serial.printf("Power restored. Out for %s\n", humanDuration(dur).c_str());
        if (WiFi.status()!=WL_CONNECTED) connectWifi();
        syncTime();
        String body = "Power is back.\n\n"
                      "Out:      " + isoTime(outageStart) + "\n"
                      "Restored: " + isoTime(end) + "\n"
                      "Duration: " + humanDuration(dur) + "\n";
        sendEmail("Power restored - out " + humanDuration(dur) +
                  " (" + clockOnly(outageStart) + " -> " + clockOnly(end) + ")", body);
      }
    }
  }

  if (state == POWER_OUT) led(true);
  else led((millis()/1000) % 2 == 0);

  if (millis()-lastNtpMs > 6UL*3600*1000) syncTime();
  delay(50);
}
