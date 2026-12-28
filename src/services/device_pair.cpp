#include "services/device_pair.h"

#include <Arduino.h>
#include <ArduinoJson.h>

#include "app_config.h"
#include "hardware/sd_logger.h"
#include "services/backend.h"
#include "services/backend_http.h"
#include "services/backend_job_rules.h"
#include "services/backend_profiles.h"
#include "services/device_name.h"
#include "services/device_pair_rules.h"
#include "services/spoolman_api.h"
#include "services/user_agent_rules.h"
#include "services/worker_heap.h"

// Stack, priority and core as the tag probe's: the request does a TLS
// handshake on this task.
#define PAIR_STACK_BYTES   16384
#define PAIR_PRIORITY      1
#define PAIR_CORE          0
#define PAIR_TIMEOUT_MS    8000

// Where 3D Filament Profiles serves the grant, under the profile's address. A
// second service that pairs brings its own paths into the profile table.
#define PAIR_CODE_PATH     "/api/v1/oauth/device/code"
#define PAIR_TOKEN_PATH    "/api/v1/oauth/token"
#define PAIR_GRANT         "urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code"

#define PAIR_DEVICE_CODE_MAX  127
#define PAIR_USER_CODE_MAX     15
#define PAIR_URL_MAX          127
#define PAIR_ERROR_MAX         31
#define PAIR_REQ_URL_MAX      159
#define PAIR_REQ_BODY_MAX     383
#define MS_PER_S             1000UL
#define PAIR_LOG_EVERY_MS    10000UL

enum PairStep : uint8_t { STEP_ASK = 0, STEP_POLL };
enum PairJob  : uint8_t { JOB_IDLE = 0, JOB_RUNNING, JOB_DONE };

static DevicePairState  s_state   = DPS_IDLE;
static uint8_t          s_profile = BP_SPOOLMAN;
static volatile PairJob s_job     = JOB_IDLE;
static PairStep         s_step    = STEP_ASK;
// The request on its way belongs to a pairing that was stopped.
static bool             s_drop    = false;
static LogGate          s_refusal_gate{};
static LogGate          s_task_gate{};

// The request, written on the loop before its task exists.
static char s_req_url[PAIR_REQ_URL_MAX + 1]   = "";
static char s_req_body[PAIR_REQ_BODY_MAX + 1] = "";

// The answer, written by the task before s_job says so. The code answer goes
// straight into what the screen reads, which it does only from DPS_WAITING
// on; a poll writes none of that, only the access.
static int  s_http = 0;
static char s_error[PAIR_ERROR_MAX + 1]             = "";
static long s_expires_in_s = 0;
static long s_interval_s   = 0;
static char s_device_code[PAIR_DEVICE_CODE_MAX + 1] = "";
static char s_user_code[PAIR_USER_CODE_MAX + 1]     = "";
static char s_code_url[PAIR_URL_MAX + 1]            = "";
static char s_page[PAIR_URL_MAX + 1]                = "";
static char s_token[SM_SECRET_MAX_LEN + 1]          = "";

static uint32_t s_gap_ms       = 0;   // the service's pace
static uint32_t s_wait_ms      = 0;   // the wait before the next poll: its pace, or longer while unreached
static uint32_t s_asked_ms     = 0;   // when the pairing was started
static uint32_t s_life_ms      = 0;
static uint32_t s_started_ms   = 0;
static uint32_t s_last_poll_ms = 0;
static uint8_t  s_misses       = 0;

static void copyField(char* out, size_t n, JsonDocument& doc, const char* key) {
  const char* v = doc[key] | "";
  // A value that does not fit is no value: cut, it would be a wrong one.
  snprintf(out, n, "%s", strlen(v) < n ? v : "");
}

static void readAnswer(Stream& body) {
  JsonDocument doc;
  if (deserializeJson(doc, body)) return;
  copyField(s_error, sizeof(s_error), doc, "error");
  if (s_step == STEP_POLL) {
    copyField(s_token, sizeof(s_token), doc, "access_token");
    return;
  }
  copyField(s_device_code, sizeof(s_device_code), doc, "device_code");
  copyField(s_user_code, sizeof(s_user_code), doc, "user_code");
  copyField(s_code_url, sizeof(s_code_url), doc, "verification_uri_complete");
  copyField(s_page, sizeof(s_page), doc, "verification_uri");
  s_expires_in_s = doc["expires_in"] | 0L;
  s_interval_s   = doc["interval"] | 0L;
}

// In a function of its own: vTaskDelete() never returns, so nothing declared
// in the task function itself would ever be destroyed.
static void pairRequest() {
  BackendHttp http;
  // A connection of its own: the kept one stays with the active backend.
  http.noPool();
  s_http = -1;
  s_error[0] = '\0';
  if (http.begin(s_req_url)) {
    char user_agent[USER_AGENT_LEN];
    userAgentFor(FW_VERSION, user_agent, sizeof(user_agent));
    http.setUserAgent(user_agent);
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");
    http.setTimeout(PAIR_TIMEOUT_MS);
    s_http = http.POST((uint8_t*)s_req_body, strlen(s_req_body));
    if (s_http > 0) readAnswer(http.getStream());
  }
  http.end();
}

static void pairTask(void* arg) {
  (void)arg;
  pairRequest();
  // Everything above is written before the state says so: the loop on the
  // other core reads the state first and the answer after.
  __sync_synchronize();
  s_job = JOB_DONE;
  vTaskDelete(NULL);
}

static bool buildRequest(PairStep step) {
  const BackendProfile& p = backendProfile(s_profile);
  // The address as the backend's own requests read it, scheme included.
  char base[PAIR_REQ_URL_MAX + 1];
  backendComposeBase(base, sizeof(base), p.fixed_url);
  const int url_len = snprintf(s_req_url, sizeof(s_req_url), "%s%s", base,
                               step == STEP_ASK ? PAIR_CODE_PATH : PAIR_TOKEN_PATH);
  int body_len;
  if (step == STEP_ASK) {
    // The name the user reads beside the code when saying yes.
    body_len = snprintf(s_req_body, sizeof(s_req_body), "client_id=%s&device_name=%s",
                        p.pair_client, spoolmanUrlEncode(deviceLabel()).c_str());
  } else {
    // The grant as an argument: its percent signs are not for snprintf to read.
    body_len = snprintf(s_req_body, sizeof(s_req_body), "grant_type=%s&device_code=%s&client_id=%s",
                        PAIR_GRANT, spoolmanUrlEncode(s_device_code).c_str(), p.pair_client);
  }
  return url_len > 0 && url_len < (int)sizeof(s_req_url) &&
         body_len > 0 && body_len < (int)sizeof(s_req_body);
}

static bool startJob(PairStep step) {
  if (!workerHeapReady("Pair", workerFloorTls(), PAIR_STACK_BYTES, &s_refusal_gate)) return false;
  if (!buildRequest(step)) {
    logSD("Pair: the request does not fit, not sent");
    return false;
  }
  s_step = step;
  // Set before the task exists, as in tag_probe_job.cpp.
  s_job = JOB_RUNNING;
  const BaseType_t ok = xTaskCreatePinnedToCore(pairTask, "pair", PAIR_STACK_BYTES, nullptr,
                                                PAIR_PRIORITY, nullptr, PAIR_CORE);
  if (ok != pdPASS) {
    s_job = JOB_IDLE;
    // Asked for again on every pass while a code is waited for: one line, not one per pass.
    if (logGateDue(&s_task_gate, millis(), PAIR_LOG_EVERY_MS)) logSD("Pair: task creation failed");
    return false;
  }
  return true;
}

static void collectCode() {
  const char* who = backendProfile(s_profile).key;
  const bool usable = s_http == 200 && pairTextUsable(s_device_code, PAIR_DEVICE_CODE_MAX) &&
                      pairTextUsable(s_user_code, PAIR_USER_CODE_MAX) &&
                      pairTextUsable(s_code_url, PAIR_URL_MAX) && !strncmp(s_code_url, "http", 4);
  if (!usable) {
    logSDf("Pair: no code from %s (HTTP %d)", who, s_http);
    s_state = s_http == 429 ? DPS_TOO_MANY : DPS_FAILED;
    return;
  }
  if (!pairTextUsable(s_page, PAIR_URL_MAX)) snprintf(s_page, sizeof(s_page), "%s", s_code_url);
  s_gap_ms       = pairGapS(s_interval_s) * MS_PER_S;
  s_wait_ms      = s_gap_ms;
  s_life_ms      = pairLifeS(s_expires_in_s) * MS_PER_S;
  s_started_ms   = millis();
  s_last_poll_ms = s_started_ms;
  s_misses       = 0;
  s_state        = DPS_WAITING;
  logSDf("Pair: code from %s, good for %lu s, asked every %lu s", who,
         (unsigned long)(s_life_ms / MS_PER_S), (unsigned long)(s_gap_ms / MS_PER_S));
}

static void collectPoll() {
  const char* who = backendProfile(s_profile).key;
  const PairPoll poll = pairPollOf(s_http, s_error, s_token[0] != '\0');
  s_last_poll_ms = millis();
  if (poll != PAIR_POLL_TOKEN) memset(s_token, 0, sizeof(s_token));
  // Any answer brings the pace back to the service's own.
  if (poll != PAIR_POLL_UNREACHED) s_wait_ms = s_gap_ms;
  switch (poll) {
    case PAIR_POLL_TOKEN:
      s_state = DPS_DONE;
      logSDf("Pair: let in by %s", who);
      break;
    case PAIR_POLL_WAIT:
      s_misses = 0;
      break;
    case PAIR_POLL_SLOWER:
      s_misses  = 0;
      s_gap_ms  = pairSlowerGapS(s_gap_ms / MS_PER_S) * MS_PER_S;
      s_wait_ms = s_gap_ms;
      break;
    case PAIR_POLL_UNREACHED:
      s_wait_ms = pairUnreachedGapS(s_wait_ms / MS_PER_S) * MS_PER_S;
      break;
    case PAIR_POLL_DENIED:
      s_state = DPS_DENIED;
      logSDf("Pair: refused on %s", who);
      break;
    case PAIR_POLL_EXPIRED:
      s_state = DPS_EXPIRED;
      logSDf("Pair: the code of %s ran out", who);
      break;
    case PAIR_POLL_RETRY:
      if (++s_misses < PAIR_RETRY_LIMIT) break;
      s_state = DPS_FAILED;
      logSDf("Pair: %s stopped answering (HTTP %d)", who, s_http);
      break;
  }
}

// The access, the code that buys it and the request that carried the code.
static void forgetSecrets() {
  memset(s_token, 0, sizeof(s_token));
  memset(s_device_code, 0, sizeof(s_device_code));
  memset(s_req_body, 0, sizeof(s_req_body));
}

static void collect() {
  s_job = JOB_IDLE;
  if (s_drop) {
    s_drop = false;
    forgetSecrets();
    return;
  }
  if (s_step == STEP_ASK) collectCode();
  else                    collectPoll();
}

bool devicePairStart(uint8_t profile) {
  if (s_state == DPS_ASKING || s_state == DPS_WAITING) return false;
  if (!backendProfilePairs(profile) || !backendProfile(profile).fixed_url[0]) return false;
  s_profile  = profile;
  s_asked_ms = millis();
  // A request of a stopped pairing may still be reading its body: what it
  // leaves is forgotten when it is collected.
  if (s_job == JOB_IDLE) forgetSecrets();
  // The tick sends the request, once a request of a stopped pairing is out of
  // the way.
  s_state = DPS_ASKING;
  logSDf("Pair: asking %s for a code", backendProfile(profile).key);
  return true;
}

void devicePairTick() {
  if (s_job == JOB_DONE) collect();
  if (s_job != JOB_IDLE) return;
  if (s_state == DPS_ASKING) {
    // The heap may be with another worker for a moment: tried again on the
    // next passes before the scale says it has no room.
    if (!startJob(STEP_ASK) && millis() - s_asked_ms >= PAIR_START_PATIENCE_S * MS_PER_S) {
      s_state = DPS_NO_ROOM;
    }
    return;
  }
  if (s_state != DPS_WAITING) return;
  const uint32_t now = millis();
  if (now - s_started_ms >= s_life_ms) {
    s_state = DPS_EXPIRED;
    logSDf("Pair: the code of %s ran out", backendProfile(s_profile).key);
    return;
  }
  if (now - s_last_poll_ms < s_wait_ms) return;
  // A poll that cannot start now is asked for again a gap later.
  if (!startJob(STEP_POLL)) s_last_poll_ms = now;
}

DevicePairState devicePairState()   { return s_state; }
uint8_t         devicePairProfile() { return s_profile; }
const char*     devicePairCode()    { return s_user_code; }
const char*     devicePairUrl()     { return s_code_url; }
const char*     devicePairPage()    { return s_page; }

bool devicePairTakeToken(char* out, size_t out_size) {
  if (s_state != DPS_DONE || !out || strlen(s_token) >= out_size) return false;
  snprintf(out, out_size, "%s", s_token);
  forgetSecrets();
  return true;
}

void devicePairStop() {
  // A request on its way still reads its body: forgotten when it is collected.
  if (s_job != JOB_IDLE) s_drop = true;
  else                   forgetSecrets();
  s_state = DPS_IDLE;
}
