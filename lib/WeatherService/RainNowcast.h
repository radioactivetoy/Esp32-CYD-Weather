#pragma once

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// Rain over the next two hours, from Open-Meteo's 15-minute forecast.
// Plain C++ (no Arduino), and evaluated against the current time so the text
// counts down between weather refreshes.

struct RainNowcast {
  static const int SLOT_S = 15 * 60;
  static const int SLOTS = 12; // 3 hours: two still ahead when a fetch is old
  uint32_t start = 0;          // UTC epoch at which slot 0 begins
  uint8_t count = 0;           // Valid slots, 0 = no data
  uint8_t tenths[SLOTS] = {};  // Rain per slot in 0.1 mm, capped at 25.5 mm

  bool operator==(const RainNowcast &o) const {
    return start == o.start && count == o.count &&
           memcmp(tenths, o.tenths, sizeof(tenths)) == 0;
  }
};

// What the home screen shows at a given moment.
struct RainOutlook {
  static const int BARS = 8; // 2 hours
  bool rain = false;         // Any rain in the window; false = show nothing
  char text[24] = "";        // "Rain in 25 min", "Rain for 1h 10m", ...
  uint8_t bars[BARS] = {};   // Rain per slot in 0.1 mm, first = current slot

  bool operator==(const RainOutlook &o) const {
    return rain == o.rain && strcmp(text, o.text) == 0 &&
           memcmp(bars, o.bars, sizeof(bars)) == 0;
  }
};

// "YYYY-MM-DDTHH:MM" in a zone utcOffset seconds ahead of UTC -> UTC epoch,
// 0 if malformed.
inline uint32_t isoLocalToEpoch(const char *iso, long utcOffset) {
  int y, mo, d, h, mi;
  if (!iso || sscanf(iso, "%d-%d-%dT%d:%d", &y, &mo, &d, &h, &mi) != 5)
    return 0;
  // Days since 1970-01-01, counting years from March so leap days come last
  int yy = mo <= 2 ? y - 1 : y;
  int mm = mo <= 2 ? mo + 9 : mo - 3;
  long days = 365L * yy + yy / 4 - yy / 100 + yy / 400 +
              (153 * mm + 2) / 5 + d - 1 - 719468L;
  return (uint32_t)((int64_t)days * 86400 + h * 3600L + mi * 60L - utcOffset);
}

inline RainOutlook rainOutlook(const RainNowcast &nc, uint32_t now) {
  RainOutlook out;
  if (nc.count == 0 || now < nc.start)
    return out;
  int first = (now - nc.start) / RainNowcast::SLOT_S; // Slot we are in
  int avail = nc.count - first;
  if (avail <= 0)
    return out; // Forecast too old
  if (avail > RainOutlook::BARS)
    avail = RainOutlook::BARS;

  int firstWet = -1;
  for (int i = 0; i < avail; i++) {
    out.bars[i] = nc.tenths[first + i];
    if (out.bars[i] > 0 && firstWet < 0)
      firstWet = i;
  }
  if (firstWet < 0)
    return out;
  out.rain = true;

  // Next change: rain starting, or the current rain ending
  int change = firstWet;
  if (firstWet == 0) {
    while (change < avail && out.bars[change] > 0)
      change++;
    if (change == avail) { // No end in sight
      snprintf(out.text, sizeof(out.text), "Rain for 2h+");
      if (avail < RainOutlook::BARS)
        snprintf(out.text, sizeof(out.text), "Rain now");
      return out;
    }
  }
  uint32_t at = nc.start + (uint32_t)(first + change) * RainNowcast::SLOT_S;
  int min = ((int)(at - now) + 150) / 300 * 5; // Nearest 5 minutes
  if (min < 5)
    min = 5;
  const char *verb = firstWet == 0 ? "for" : "in";
  if (min < 60)
    snprintf(out.text, sizeof(out.text), "Rain %s %d min", verb, min);
  else if (min % 60 == 0)
    snprintf(out.text, sizeof(out.text), "Rain %s %dh", verb, min / 60);
  else
    snprintf(out.text, sizeof(out.text), "Rain %s %dh %dm", verb, min / 60,
             min % 60);
  return out;
}

// Bar height for a slot: square root scale, full height from 2.5 mm per
// 15 minutes (10 mm/h, heavy rain), so light rain still shows.
inline int rainBarHeight(uint8_t tenths, int minH, int maxH) {
  float f = sqrtf(tenths / 25.0f);
  int h = (int)lroundf(maxH * (f > 1 ? 1 : f));
  return h < minH ? minH : h;
}
