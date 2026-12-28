#pragma once

#include <stddef.h>
#include <stdint.h>

// ============================================================
//  DEVICE PAIRING
//
//  An online service that knows the scale as a client lets it in without a
//  key being copied: the scale asks for a code, shows it, and the user says
//  yes on the service's own page, signed in there. Meanwhile the scale asks
//  whether it may come in, and is handed its access when the answer is yes
//  (OAuth 2.0 device authorization grant, RFC 8628; the client is public, so
//  there is no secret in the firmware).
//
//  Each request runs on a task of its own, the shape of tag_probe_job.cpp:
//  the loop starts it, keeps looping, and collects the answer on a later
//  pass. Nothing in here touches LVGL or NVS: the screen reads the state
//  (ui/pair_screen.cpp), and storing the access is the caller's.
// ============================================================

enum DevicePairState : uint8_t {
  DPS_IDLE = 0,
  DPS_ASKING,     // the code is on its way
  DPS_WAITING,    // the code is shown, the user has not answered
  DPS_DONE,       // let in: devicePairTakeToken() hands out the access
  DPS_DENIED,     // the user said no
  DPS_EXPIRED,    // the code ran out
  DPS_FAILED,     // the service did not answer, or not usably
  DPS_TOO_MANY,   // the service hands out no code right now: asked too often
  DPS_NO_ROOM     // the request could not be sent: the scale's memory is in use
};

// Asks the profile's service for a code: the next tick sends the request.
// False when a pairing is under way or the profile is not one that pairs.
bool devicePairStart(uint8_t profile);

// From appLoop(): collects answers and asks again at the service's pace.
void devicePairTick();

DevicePairState devicePairState();
uint8_t         devicePairProfile();

// Valid from DPS_WAITING on: what the user types, and the page that already
// carries it, for the QR code. The address without the code for reading.
const char* devicePairCode();
const char* devicePairUrl();
const char* devicePairPage();

// Once, in DPS_DONE: copies the access out and forgets it here. False when
// there is none or it does not fit, with nothing copied.
bool devicePairTakeToken(char* out, size_t out_size);

// Back to DPS_IDLE, whatever the state. A request still on its way finishes
// and its answer is dropped.
void devicePairStop();
