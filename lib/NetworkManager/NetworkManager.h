#pragma once

#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <vector>

class NetworkManager {
public:
  // Reads the saved settings and sets the time zone. Call first in setup():
  // night mode and the LED need them before WiFi is up.
  static void loadSettings();
  static void begin();
  static void reset();

  static void handleClient(); // New: Handle web requests

  // Keeps WiFi up. Call every pass of the network task; never blocks.
  // The Arduino core retries a lost connection only once and only for some
  // disconnect reasons, so this keeps retrying: reconnect() every 15s, a
  // full disconnect/begin after 2 min, a clean restart after 10 min offline.
  // Returns true while connected.
  static bool maintainWiFi();

  // Receives user-facing status messages (e.g. WiFi setup instructions).
  // A callback keeps this module independent of the GUI.
  static void setStatusCallback(void (*cb)(const char *msg));

  static String getCity();
  static String getBusStop();
  static String getAppId();
  static String getAppKey();

  // New: Improvements
  static String getTimezone();
  static bool getNightModeEnabled();
  static int getNightStart();
  static int getNightEnd();
  static String getOwmApiKey();


  static String getStockSymbols();
  static String getLedBrightness();
  static std::vector<String> getBusStops(); // Split "2156,1234"
  // Walk to the stop at this position in getBusStops(); 0: not set
  static int getWalkMinutes(size_t stopIndex);
  // Split "Barcelona,Madrid", or "Paris,FR;London,GB" when ';' is used
  static std::vector<String> getCities();

  // Legacy method if used
  static bool isConnected() { return WiFi.status() == WL_CONNECTED; }

private:
  static Preferences prefs;
  static WebServer server; // New: Web Server instance
  static String city;
  static String busStop;
  static String walkTimes; // "5,,8": minutes per bus stop, in order
  static String appId;
  static String appKey;
  static String timezone;     // POSIX rule
  static String timezoneName; // "Europe/Madrid"; empty if never saved
  static bool nightMode;
  static int nightStart;
  static int nightEnd;
  static String owmApiKey;
  static String stockSymbols;
  static String ledBrightness;
  static String webPassword; // Optional HTTP basic auth for the settings page
  static bool shouldSaveConfig;
  static void (*statusCallback)(const char *msg);
  static bool checkAuth();
  static void setupOTA();
  static void saveConfigCallback();
  static void configModeCallback(WiFiManager *myWiFiManager);

  // New: Web Handlers
  static void handleRoot();
  static void handleSave();
};
