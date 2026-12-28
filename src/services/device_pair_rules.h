#pragma once

#include <stdint.h>
#include <string.h>

// What a service answers while the scale waits to be let in (OAuth 2.0 device
// authorization grant, RFC 8628), and what the scale does next. Pure logic: no
// Arduino, no state.

// The pace the service asks for, kept within sane bounds: a missing or absurd
// value must neither hammer the service nor stall the screen.
#define PAIR_GAP_DEFAULT_S      5
#define PAIR_GAP_MAX_S         60
#define PAIR_GAP_STEP_S         5    // "slow_down" adds this much (RFC 8628, 3.5)
// How long a code is good for.
#define PAIR_LIFE_DEFAULT_S   600
#define PAIR_LIFE_MIN_S        60
#define PAIR_LIFE_MAX_S      1800
// Polls in a row the service answered without saying anything about the code
// before the scale gives up. A poll that never reached it does not count: the
// code's own life ends that wait.
#define PAIR_RETRY_LIMIT        5
// How long a request that cannot start yet (the heap is with another worker)
// is tried again before the scale says so.
#define PAIR_START_PATIENCE_S  15

enum PairPoll : uint8_t {
  PAIR_POLL_TOKEN = 0,   // let in: the answer carries the access
  PAIR_POLL_WAIT,        // the user has not answered yet
  PAIR_POLL_SLOWER,      // asked too often: wait longer, keep asking
  PAIR_POLL_DENIED,      // the user said no
  PAIR_POLL_EXPIRED,     // the code ran out or was used
  PAIR_POLL_RETRY,       // an answer that says nothing about the code: ask again
  PAIR_POLL_UNREACHED    // the service was not reached: ask again, less often
};

// `error` is the answer's "error" member, nullptr or "" without one.
inline PairPoll pairPollOf(int http_code, const char* error, bool has_token) {
  if (http_code <= 0) return PAIR_POLL_UNREACHED;
  if (http_code == 200) return has_token ? PAIR_POLL_TOKEN : PAIR_POLL_RETRY;
  // The service's own limit on this address, not a verdict on the code.
  if (http_code == 429) return PAIR_POLL_SLOWER;
  if (http_code != 400 || !error) return PAIR_POLL_RETRY;
  if (!strcmp(error, "authorization_pending")) return PAIR_POLL_WAIT;
  if (!strcmp(error, "slow_down"))             return PAIR_POLL_SLOWER;
  if (!strcmp(error, "access_denied"))         return PAIR_POLL_DENIED;
  if (!strcmp(error, "expired_token"))         return PAIR_POLL_EXPIRED;
  return PAIR_POLL_RETRY;
}

inline uint32_t pairGapS(long interval_s) {
  if (interval_s <= 0) return PAIR_GAP_DEFAULT_S;
  return interval_s > PAIR_GAP_MAX_S ? PAIR_GAP_MAX_S : (uint32_t)interval_s;
}

inline uint32_t pairSlowerGapS(uint32_t gap_s) {
  const uint32_t next = gap_s + PAIR_GAP_STEP_S;
  return next > PAIR_GAP_MAX_S ? PAIR_GAP_MAX_S : next;
}

// The wait after a poll that did not reach the service: doubled each time
// (RFC 8628, 3.5), back to the service's own pace with its next answer.
inline uint32_t pairUnreachedGapS(uint32_t gap_s) {
  const uint32_t next = gap_s * 2;
  return next > PAIR_GAP_MAX_S ? PAIR_GAP_MAX_S : next;
}

inline uint32_t pairLifeS(long expires_in_s) {
  if (expires_in_s <= 0) return PAIR_LIFE_DEFAULT_S;
  if (expires_in_s < PAIR_LIFE_MIN_S) return PAIR_LIFE_MIN_S;
  return expires_in_s > PAIR_LIFE_MAX_S ? PAIR_LIFE_MAX_S : (uint32_t)expires_in_s;
}

// What the user reads off the screen and types: short enough for one line,
// and nothing in it that a label or a QR code would trip over.
inline bool pairTextUsable(const char* s, size_t max_len) {
  if (!s || !s[0]) return false;
  size_t n = 0;
  for (; s[n]; n++) {
    const unsigned char c = (unsigned char)s[n];
    if (c <= 0x20 || c >= 0x7f || c == '"' || c == '\\' || c == '<' || c == '>') return false;
  }
  return n <= max_len;
}
