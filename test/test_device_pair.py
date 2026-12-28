"""Compile the production reading of a service's answers while the scale waits
to be let in, and check what each answer means and how the pace is kept
(services/device_pair_rules.h)."""
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).parents[1]
source = r"""
#include "services/device_pair_rules.h"
#include <cassert>

int main() {
  // Let in: only with the access in the answer.
  assert(pairPollOf(200, nullptr, true) == PAIR_POLL_TOKEN);
  assert(pairPollOf(200, "", false) == PAIR_POLL_RETRY);

  // The four answers of RFC 8628 while waiting.
  assert(pairPollOf(400, "authorization_pending", false) == PAIR_POLL_WAIT);
  assert(pairPollOf(400, "slow_down", false) == PAIR_POLL_SLOWER);
  assert(pairPollOf(400, "access_denied", false) == PAIR_POLL_DENIED);
  assert(pairPollOf(400, "expired_token", false) == PAIR_POLL_EXPIRED);

  // The service's own limit slows the asking down, it does not end it.
  assert(pairPollOf(429, nullptr, false) == PAIR_POLL_SLOWER);

  // Nothing that says anything about the code: asked again.
  assert(pairPollOf(400, nullptr, false) == PAIR_POLL_RETRY);
  assert(pairPollOf(400, "", false) == PAIR_POLL_RETRY);
  assert(pairPollOf(400, "invalid_client", false) == PAIR_POLL_RETRY);
  const int silent[] = {500, 502, 503};
  for (int code : silent) assert(pairPollOf(code, "access_denied", false) == PAIR_POLL_RETRY);
  // Not reached at all: no verdict, whatever is left in the buffers.
  const int unreached[] = {-1, -11, 0};
  for (int code : unreached) assert(pairPollOf(code, "access_denied", true) == PAIR_POLL_UNREACHED);
  // A token beside an error status is not taken.
  assert(pairPollOf(400, "authorization_pending", true) == PAIR_POLL_WAIT);

  // The pace: the service's, within bounds.
  assert(pairGapS(5) == 5);
  assert(pairGapS(0) == PAIR_GAP_DEFAULT_S);
  assert(pairGapS(-3) == PAIR_GAP_DEFAULT_S);
  assert(pairGapS(3600) == PAIR_GAP_MAX_S);
  assert(pairSlowerGapS(5) == 10);
  assert(pairSlowerGapS(58) == PAIR_GAP_MAX_S);
  assert(pairSlowerGapS(PAIR_GAP_MAX_S) == PAIR_GAP_MAX_S);
  assert(pairUnreachedGapS(5) == 10);
  assert(pairUnreachedGapS(40) == PAIR_GAP_MAX_S);
  assert(pairUnreachedGapS(PAIR_GAP_MAX_S) == PAIR_GAP_MAX_S);

  // How long a code is waited for.
  assert(pairLifeS(600) == 600);
  assert(pairLifeS(0) == PAIR_LIFE_DEFAULT_S);
  assert(pairLifeS(5) == PAIR_LIFE_MIN_S);
  assert(pairLifeS(86400) == PAIR_LIFE_MAX_S);

  // What goes on the screen and into the QR code.
  assert(pairTextUsable("WDJB-MJHT", 15));
  assert(pairTextUsable("https://3dfilamentprofiles.com/connect?code=WDJB-MJHT", 127));
  assert(!pairTextUsable("", 15));
  assert(!pairTextUsable(nullptr, 15));
  assert(!pairTextUsable("WDJB MJHT", 15));
  assert(!pairTextUsable("WDJB\nMJHT", 15));
  assert(!pairTextUsable("<b>", 15));
  assert(!pairTextUsable("WDJB-MJHT-WDJB-MJHT", 15));
  assert(!pairTextUsable("caf\xc3\xa9", 15));
  return 0;
}
"""

with tempfile.TemporaryDirectory() as tmp:
    cpp = Path(tmp) / "t.cpp"
    binary = Path(tmp) / "t"
    cpp.write_text(source, encoding="utf-8")
    subprocess.run(["c++", "-std=c++17", f"-I{root / 'src'}", str(cpp), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("device pair: ok")
