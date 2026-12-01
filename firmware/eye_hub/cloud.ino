// ---------- internet control ("cloud"): phones talk to the robot through a public MQTT broker ----------
// Works from any browser (iPhone Safari too) and away from home. End-to-end encrypted with a 16-byte link key K that
// only the robot and linked phones know (same scheme as docs/app/cloud.js):
//   topic id = hex(SHA-256("eyebot-topic|" + K))[0..20]   topics eyebot1/<id>/in (phone -> robot), eyebot1/<id>/out
//   AES key  = SHA-256("eyebot-key|" + K)                  AES-256-GCM, 12-byte random nonce, AAD "in" / "out"
//   message  = nonce | ciphertext | tag ; plaintext = "<unix seconds> <text line>"
// The broker only sees random-looking topics and ciphertext. Messages older than 5 minutes or seen before are dropped.
// A phone gets K by scanning the "link code" QR (Info screen, 2nd page) or over Bluetooth (CLOUD command).
// (Arduino appends this tab after eye_hub.ino: eye_hub.ino only calls the functions here.)

// Plain MQTT (no TLS) on purpose: every message is already end-to-end encrypted and authenticated (AES-GCM, replay
// checks), and a TLS session would hold ~60 KB of the robot's RAM all the time, leaving too little for downloads.
// Someone on the network sees only a random topic and ciphertext. (Browsers must use wss://, which costs nothing here.)
#define CLOUD_URI "mqtt://broker.hivemq.com:1883"
#define CLOUD_WINDOW_S 300
#define CLOUD_ACTIVE_MS 90000          // replies go out while a phone has spoken in the last 90 s

esp_mqtt_client_handle_t cloudCli = nullptr;
volatile bool cloudUp = false;
volatile uint32_t cloudLastRx = 0, cloudBad = 0;
bool cloudEnabled = true, cloudKeyReady = false;
uint8_t cloudKey[16], cloudAes[32];
char cloudTopicIn[40], cloudTopicOut[40];
uint8_t cloudSeen[32][8];
int cloudSeenPos = 0;
uint8_t linkQr[29 * 29];               // the link-code QR for the Info screen (version 2 = 25 x 25)
int linkQrN = 0;

static void cloudSha(const char *prefix, const uint8_t *k, uint8_t out[32]) {
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  mbedtls_sha256_update(&c, (const uint8_t *)prefix, strlen(prefix));
  mbedtls_sha256_update(&c, k, 16);
  mbedtls_sha256_finish(&c, out);
  mbedtls_sha256_free(&c);
}

static void cloudDerive() {
  uint8_t h[32];
  cloudSha("eyebot-topic|", cloudKey, h);
  char id[21];
  for (int i = 0; i < 10; i++) snprintf(id + 2 * i, 3, "%02x", h[i]);
  snprintf(cloudTopicIn, sizeof cloudTopicIn, "eyebot1/%s/in", id);
  snprintf(cloudTopicOut, sizeof cloudTopicOut, "eyebot1/%s/out", id);
  cloudSha("eyebot-key|", cloudKey, cloudAes);
  cloudKeyReady = true;
}

void cloudInit() {   // from setup(): load (or create) the link key
  cloudEnabled = prefs.getBool("cloud", true);
  if (prefs.getBytes("ckey", cloudKey, 16) != 16) {
    esp_fill_random(cloudKey, 16);
    prefs.putBytes("ckey", cloudKey, 16);
  }
  cloudDerive();
}

String cloudCode() {   // "EB1." + base64url(K) without padding (22 characters)
  static const char *A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  String s = "EB1.";
  uint32_t acc = 0;
  int bits = 0;
  for (int i = 0; i < 16; i++) {
    acc = (acc << 8) | cloudKey[i];
    bits += 8;
    while (bits >= 6) { bits -= 6; s += A[(acc >> bits) & 63]; }
  }
  if (bits) s += A[(acc << (6 - bits)) & 63];
  return s;
}

// out = nonce(12) | ciphertext(n) | tag(16)
static bool cloudSeal(const char *aad, const uint8_t *pt, size_t n, uint8_t *out) {
  esp_fill_random(out, 12);
  mbedtls_gcm_context g;
  mbedtls_gcm_init(&g);
  bool ok = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, cloudAes, 256) == 0 &&
            mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, n, out, 12, (const uint8_t *)aad, strlen(aad), pt, out + 12, 16, out + 12 + n) == 0;
  mbedtls_gcm_free(&g);
  return ok;
}

static int cloudOpen(const char *aad, const uint8_t *in, size_t n, uint8_t *pt) {   // -> plaintext length or -1
  if (n < 12 + 16 + 2) return -1;
  size_t m = n - 28;
  mbedtls_gcm_context g;
  mbedtls_gcm_init(&g);
  int rc = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, cloudAes, 256);
  if (rc == 0) rc = mbedtls_gcm_auth_decrypt(&g, m, in, 12, (const uint8_t *)aad, strlen(aad), in + 12 + m, 16, in + 12, pt);
  mbedtls_gcm_free(&g);
  return rc == 0 ? (int)m : -1;
}

// MQTT task: checks every message and queues good ones as commands (source 'C').
static void cloudEvent(void *arg, esp_event_base_t base, int32_t id, void *data) {
  esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)data;
  if (id == MQTT_EVENT_CONNECTED) {
    cloudUp = true;
    esp_mqtt_client_subscribe(cloudCli, cloudTopicIn, 1);   // QoS 1 + persistent session: queued while we are away
  } else if (id == MQTT_EVENT_DISCONNECTED) {
    cloudUp = false;
  } else if (id == MQTT_EVENT_DATA) {
    if (e->current_data_offset != 0 || e->total_data_len != e->data_len) return;           // no fragments
    if (e->topic_len != (int)strlen(cloudTopicIn) || memcmp(e->topic, cloudTopicIn, e->topic_len) != 0) return;
    if (e->data_len < 30 || e->data_len > 28 + CMD_LEN) { cloudBad++; return; }
    static uint32_t win = 0, cnt = 0;                                                         // at most 20 per second
    if (millis() - win > 1000) { win = millis(); cnt = 0; }
    if (++cnt > 20) return;
    uint8_t pt[CMD_LEN + 32];
    int n = cloudOpen("in", (const uint8_t *)e->data, e->data_len, pt);
    if (n < 0) { cloudBad++; return; }
    pt[n] = 0;
    char *sp = strchr((char *)pt, ' ');
    time_t now = time(nullptr);
    long t = atol((char *)pt);
    if (!sp || now < 1700000000 || labs(t - (long)now) > CLOUD_WINDOW_S) { cloudBad++; return; }
    for (int i = 0; i < 32; i++) if (memcmp(cloudSeen[i], e->data, 8) == 0) { cloudBad++; return; }   // replay
    memcpy(cloudSeen[cloudSeenPos], e->data, 8);
    cloudSeenPos = (cloudSeenPos + 1) % 32;
    cloudLastRx = millis() ? millis() : 1;
    pushCmd(String(sp + 1), 'C');
  }
}

static void cloudStop() {
  if (!cloudCli) return;
  esp_mqtt_client_stop(cloudCli);
  esp_mqtt_client_destroy(cloudCli);
  cloudCli = nullptr;
  cloudUp = false;
}

// From service(): start once Wi-Fi is up (the client reconnects by itself afterwards), stop when switched off.
void cloudTick() {
  if (!cloudEnabled || !cloudKeyReady) { cloudStop(); return; }
  if (cloudCli || WiFi.status() != WL_CONNECTED) return;
  static uint32_t lastTry = 0;
  if (lastTry && millis() - lastTry < 10000) return;
  lastTry = millis() ? millis() : 1;
  static char cid[40];
  snprintf(cid, sizeof cid, "eyebot-%s", cloudTopicIn + 8);   // fixed per link key, so the broker keeps our session
  char *slash = strchr(cid, '/');
  if (slash) *slash = 0;
  esp_mqtt_client_config_t cfg = {};
  cfg.broker.address.uri = CLOUD_URI;
  cfg.credentials.client_id = cid;
  cfg.session.keepalive = 60;
  cfg.session.disable_clean_session = true;
  cfg.network.reconnect_timeout_ms = 10000;
  cfg.network.timeout_ms = 10000;
  cfg.buffer.size = 1024;
  cfg.buffer.out_size = 1024;
  cloudCli = esp_mqtt_client_init(&cfg);
  if (!cloudCli) return;
  esp_mqtt_client_register_event(cloudCli, MQTT_EVENT_ANY, cloudEvent, nullptr);
  esp_mqtt_client_start(cloudCli);
}

// Called by say(): sends the line to linked phones while one of them is active.
void cloudSay(const String &s) {
  if (!cloudCli || !cloudLastRx || millis() - cloudLastRx > CLOUD_ACTIVE_MS || !timeOk()) return;
  if (s.startsWith("SHOT") || s.startsWith("SCRIPTSHOT") || s.length() > 700) return;
  String p = String((long)time(nullptr)) + " " + s;
  size_t n = p.length();
  uint8_t *out = (uint8_t *)malloc(n + 28);
  if (!out) return;
  if (cloudSeal("out", (const uint8_t *)p.c_str(), n, out)) {
    // while the link is paused / reconnecting (after a download) the line waits in the client's outbox
    if (cloudUp) esp_mqtt_client_publish(cloudCli, cloudTopicOut, (const char *)out, n + 28, 0, 0);
    else esp_mqtt_client_enqueue(cloudCli, cloudTopicOut, (const char *)out, n + 28, 0, 0, true);
  }
  free(out);
}

void cloudHalt() { cloudStop(); }   // Wi-Fi switched off (power.ino)

int cloudState() { return !cloudEnabled ? 0 : (cloudUp ? 2 : 1); }   // 0 off, 1 connecting, 2 online

// CLOUD | CLOUD ON | CLOUD OFF | CLOUD NEWKEY
void cloudCommand(String arg) {
  arg.toUpperCase();
  if (arg == "ON" || arg == "OFF") { cloudEnabled = arg == "ON"; prefs.putBool("cloud", cloudEnabled); }
  else if (arg == "NEWKEY") {          // every linked phone loses access; they must scan the new link code
    cloudStop();
    esp_fill_random(cloudKey, 16);
    prefs.putBytes("ckey", cloudKey, 16);
    cloudDerive();
    linkQrN = 0;
  } else if (arg.length()) { say("ERR use: CLOUD [ON|OFF|NEWKEY]"); return; }
  say("CLOUD on=" + String(cloudEnabled ? 1 : 0) + " state=" + String(cloudState()) + " code=" + cloudCode());
}

static void cloudQrCopy(esp_qrcode_handle_t q) {
  int n = esp_qrcode_get_size(q);
  if (n > 29) { linkQrN = 0; return; }
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++) linkQr[y * n + x] = esp_qrcode_get_module(q, x, y) ? 1 : 0;
  linkQrN = n;
}

void makeLinkQr() {   // QR of the link code, made on the robot (the key is different on every robot)
  if (linkQrN) return;
  esp_qrcode_config_t cfg = {};
  cfg.display_func = cloudQrCopy;
  cfg.max_qrcode_version = 3;
  cfg.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
  esp_qrcode_generate(&cfg, cloudCode().c_str());
}
