// Device updates, the parts with no hardware in them: the version file, version order and
// the rule for keeping or dropping a freshly installed version.
#pragma once
#include <stdint.h>

#include <string>

namespace upd {

struct Info {
  std::string version;  // "2.10.0"
  std::string file;     // app image, next to the version file
  std::string sig;      // base64 ECDSA signature of the image
  uint32_t size = 0;
};

// Reads the entry for board ("v3" or "v4") from the version file. False unless every field is usable.
bool parseVersionFile(const char *json, const char *board, Info &out);

// True when latest is a plain release number above current. current may carry a suffix
// ("2.9.0-3-gabc123", a build made after 2.9.0). Anything unreadable is never newer.
bool isNewer(const std::string &latest, const std::string &current);

// ---- a new version on trial

enum class Verdict : uint8_t { Wait, Keep, GoBack };

struct Health {
  uint32_t upMs = 0;
  bool wifiConfigured = false;
  bool manualSetup = false;  // someone opened setup mode by hand
  bool receiveOnly = false;
  bool radioOk = false;
  bool nodeConnected = false;
  bool priceShown = false;
  int pairs = 0;
};

const uint32_t kSettleMs = 60000;          // shortest run that proves anything without a price
const uint32_t kTrialMs = 10 * 60 * 1000;  // no proof by then: go back

Verdict judge(const Health &h);

}  // namespace upd
