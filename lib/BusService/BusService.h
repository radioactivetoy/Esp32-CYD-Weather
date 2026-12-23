#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <vector>

struct BusArrival {
  String line;
  String destination;
  int seconds = 0; // Seconds until arrival at fetch time
};

struct BusData {
  String stopName;
  String stopCode;
  std::vector<BusArrival> arrivals;
  uint32_t lastUpdate = 0;
  int walkMinutes = 0; // Walk to the stop, from the settings; 0: not set
};

class BusService {
public:
  // Returns true if successful. Populates data.
  // stopCode: e.g. "2543"
  // lineFilter: e.g. "V15". If empty, returns all lines.
  static bool updateBusTimes(BusData &data, String stopCode, String appId,
                             String appKey);
};
