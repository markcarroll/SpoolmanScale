#pragma once

#include <stdint.h>

// ============================================================
//  PAIRING WITH AN ONLINE SERVICE
//
//  The screen for a service that lets the scale in by a code rather than a
//  typed key (services/device_pair.h): the code large, the service's page as
//  a QR code beside it, and what the service has answered so far. It stays
//  until the service has said yes or no, the code has run out, or the user
//  leaves.
//
//  Built when it opens and released when it closes. Cancel only raises a
//  flag, as on the link wait card: the loop closes the screen.
// ============================================================

// Asks the profile's service for a code and shows the screen over whatever is
// there. From the loop, never from an event handler.
void showPairScreen(uint8_t profile);
// Takes the screen down and ends the pairing with it. For whatever builds
// another screen over this one: a code nobody can see must not let the scale
// in later.
void closePairScreen();

// From appLoop(): follows the pairing, stores the access when it arrives
// (backendProfileStoreOnline(), or the active profile's own way) and closes.
void pairScreenTick();
