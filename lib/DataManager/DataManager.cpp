#include "DataManager.h"
#include "GuiController.h"
#include "LedController.h"
#include "NetUtils.h"
#include "NetworkManager.h"
#include <esp_task_wdt.h> // Hardware Watchdog

// Task watchdog timeout for the network task. Generous on purpose: a single
// HTTPS call can block for several seconds (TLS handshake + 5s timeouts) and a
// stock refresh chains one call per symbol (StockService feeds it in between).
static const uint32_t NET_WDT_TIMEOUT_S = 60;

static const uint32_t MIN_REQUEST_GAP_MS = 1000;           // Global rate limit
// The selected city, and the first one (the LED follows it)
static const uint32_t WEATHER_REFRESH_MS = 15UL * 60000UL;
// Other cities: switching to one refetches it anyway once it is older than
// WEATHER_SWITCH_STALE_MS, so this only keeps what shows meanwhile reasonable.
static const uint32_t WEATHER_BACKGROUND_REFRESH_MS = 60UL * 60000UL;
static const uint32_t WEATHER_SWITCH_STALE_MS = 10UL * 60000UL; // Refetch on switch
static const uint32_t BUS_REFRESH_MS = 60000UL; // Stop shown on screen
// A forced refresh is skipped for data younger than this
static const uint32_t BUS_JUST_REFRESHED_MS = 15000UL;
static const uint32_t STOCK_REFRESH_MS = 5UL * 60000UL;

// Wrap-safe "now has reached deadline"
static bool timeReached(uint32_t now, uint32_t deadline) {
  return (int32_t)(now - deadline) >= 0;
}

// Retry delay after consecutive failures: 30s, 1m, 2m, 4m, 8m, then 15m.
static uint32_t backoffMs(uint8_t failCount) {
  uint8_t shift = failCount > 0 ? failCount - 1 : 0;
  if (shift > 5)
    shift = 5;
  uint32_t ms = 30000UL << shift;
  return ms > 900000UL ? 900000UL : ms;
}

// Large structs used only by the network task, kept OFF its stack: a
// WeatherData is ~1KB, and the TLS handshake underneath each request needs
// several KB of stack on its own (NetTask has 10KB in total).
static WeatherData s_fetchWeather;
static const WeatherData s_emptyWeather;

// millis() timestamp that is never 0 (0 means "never updated" in the caches).
static uint32_t stamp() {
  uint32_t m = millis();
  return m ? m : 1;
}

// Defines
SemaphoreHandle_t DataManager::dataMutex = NULL;

WeatherData DataManager::weatherData;
BusData DataManager::busData;
std::vector<StockItem> DataManager::stockData;

std::atomic<bool> DataManager::weatherDataUpdated{false};
std::atomic<bool> DataManager::busDataUpdated{false};
std::atomic<bool> DataManager::stockDataUpdated{false};

std::atomic<int> DataManager::currentUpdatingCityIndex{-1};
std::atomic<int> DataManager::currentUpdatingBusIndex{-1};
std::atomic<bool> DataManager::isUpdatingStock{false};
std::atomic<uint32_t> DataManager::stockLastUpdateTime{0};

std::atomic<bool> DataManager::weatherStatusChanged{false};
std::atomic<bool> DataManager::busStatusChanged{false};

std::atomic<bool> DataManager::manualBusTrigger{false};
std::atomic<bool> DataManager::manualWeatherTrigger{false};
std::atomic<bool> DataManager::manualStockTrigger{false};

std::vector<CityWeatherCache> DataManager::cityCaches;
std::vector<BusStopCache> DataManager::busCaches;

bool DataManager::isWeatherUpdating(int cityIndex) {
  return currentUpdatingCityIndex == cityIndex;
}
bool DataManager::isBusUpdating(int busIndex) {
  return currentUpdatingBusIndex == busIndex;
}
bool DataManager::isStockUpdating() { return isUpdatingStock; }
uint32_t DataManager::getStockLastUpdate() { return stockLastUpdateTime; }

bool DataManager::getWeatherStatusChanged() {
  return weatherStatusChanged.exchange(false);
}

bool DataManager::getBusStatusChanged() {
  return busStatusChanged.exchange(false);
}

void DataManager::begin() {
  dataMutex = xSemaphoreCreateMutex();

  // Start Background Task
  xTaskCreatePinnedToCore(networkTask, "NetTask", 10240, NULL, 1, NULL, 0);
}

bool DataManager::getWeatherData(WeatherData &out) {
  bool updated = false;
  if (xSemaphoreTake(dataMutex, 5) == pdTRUE) { // Short wait
    if (weatherDataUpdated) {
      out = weatherData;
      weatherDataUpdated = false; // Clear flag
      updated = true;
    }
    xSemaphoreGive(dataMutex);
  }
  return updated;
}

bool DataManager::getBusData(BusData &out) {
  bool updated = false;
  if (xSemaphoreTake(dataMutex, 5) == pdTRUE) {
    if (busDataUpdated) {
      out = busData;
      busDataUpdated = false;
      updated = true;
    }
    xSemaphoreGive(dataMutex);
  }
  return updated;
}

bool DataManager::getStockData(std::vector<StockItem> &out) {
  bool updated = false;
  if (xSemaphoreTake(dataMutex, 5) == pdTRUE) {
    if (stockDataUpdated) {
      out = stockData;
      stockDataUpdated = false;
      updated = true;
    }
    xSemaphoreGive(dataMutex);
  }
  return updated;
}

void DataManager::triggerBusUpdate() { manualBusTrigger = true; }
void DataManager::triggerWeatherUpdate() { manualWeatherTrigger = true; }
void DataManager::triggerStockUpdate() { manualStockTrigger = true; }

// --- PUBLISHING (cache -> UI) ---
// The visible index is read under the mutex, so whichever task publishes last
// always publishes what is on screen now. Without data yet, a placeholder that
// only carries the name goes out, so the UI never shows another city's numbers.

void DataManager::publishVisibleCity() {
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  size_t idx = GuiController::getCityIndex();
  if (idx < cityCaches.size()) {
    const CityWeatherCache &c = cityCaches[idx];
    if (c.hasData) {
      weatherData = c.data;
    } else {
      weatherData = s_emptyWeather;
      weatherData.cityName =
          c.resolvedName.length() > 0 ? c.resolvedName : c.cityName;
    }
    weatherDataUpdated = true;
  }
  xSemaphoreGive(dataMutex);
}

void DataManager::publishVisibleBus() {
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  size_t idx = GuiController::getBusIndex();
  if (idx < busCaches.size()) {
    const BusStopCache &b = busCaches[idx];
    if (b.hasData) {
      busData = b.data;
    } else {
      busData = BusData();
      busData.stopCode = b.id;
    }
    busData.walkMinutes = NetworkManager::getWalkMinutes(idx);
    busDataUpdated = true;
  }
  xSemaphoreGive(dataMutex);
}

// --- BACKGROUND TASK (The "Brain") ---
void DataManager::networkTask(void *parameter) {
  while (dataMutex == NULL)
    vTaskDelay(10);

  // GuiController::showLoadingScreen only queues the message under its own
  // mutex; the GUI task draws it.
  GuiController::showLoadingScreen("Connecting WiFi...");
  NetworkManager::setStatusCallback(
      [](const char *msg) { GuiController::showLoadingScreen(msg); });
  NetworkManager::begin();

  // Subscribe to the task watchdog only now: the WiFi config portal above may
  // legitimately block for minutes.
  esp_task_wdt_init(NET_WDT_TIMEOUT_S, true);
  esp_task_wdt_add(NULL);

  // Between chained requests, keep the watchdog fed and the settings page alive
  NetUtils::requestHook() = []() {
    esp_task_wdt_reset();
    NetworkManager::handleClient();
  };

  // Show the IP briefly: it's needed for the settings page and OTA uploads
  String fetchMsg = "Fetching weather...\n\nhttp://" +
                    WiFi.localIP().toString() + "\nweatherclock.local";
  GuiController::showLoadingScreen(fetchMsg.c_str());

  // --- INITIAL SETUP --- (config only changes via the web UI, which reboots)
  std::vector<String> cities = NetworkManager::getCities();
  std::vector<String> stopIds = NetworkManager::getBusStops();
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  cityCaches.resize(cities.size());
  for (size_t i = 0; i < cities.size(); i++)
    cityCaches[i].cityName = cities[i];
  busCaches.resize(stopIds.size());
  for (size_t i = 0; i < stopIds.size(); i++)
    busCaches[i].id = stopIds[i];
  xSemaphoreGive(dataMutex);
  GuiController::setCityCount(cities.size());
  GuiController::setBusStopCount(stopIds.size());

  const String owmKey = NetworkManager::getOwmApiKey();
  const String appId = NetworkManager::getAppId();
  const String appKey = NetworkManager::getAppKey();
  const String stockSymbols = NetworkManager::getStockSymbols();

  // --- FETCHING (each performs network requests) ---

  auto fetchCity = [&](int idx) {
    CityWeatherCache &c = cityCaches[idx];
    Serial.printf("NETWORK: Updating City %d: %s\n", idx, c.cityName.c_str());

    currentUpdatingCityIndex = idx;
    if (idx == GuiController::getCityIndex()) {
      weatherStatusChanged = true;    // Signal UI
      vTaskDelay(pdMS_TO_TICKS(50)); // Let the UI paint the yellow dot
    }

    bool ok = true;
    if (!c.hasCoords) {
      String resolved;
      ok = WeatherService::lookupCoordinates(c.cityName, c.lat, c.lon,
                                             resolved, owmKey);
      c.hasCoords = ok;
      xSemaphoreTake(dataMutex, portMAX_DELAY);
      c.resolvedName = resolved;
      xSemaphoreGive(dataMutex);
      esp_task_wdt_reset();
    }

    WeatherData &temp = s_fetchWeather; // Static, see s_fetchWeather above
    temp = s_emptyWeather;              // Fresh defaults for every fetch
    if (ok)
      ok = WeatherService::updateWeather(temp, c.lat, c.lon, owmKey);
    currentUpdatingCityIndex = -1;

    uint32_t t = stamp();
    if (ok) {
      temp.cityName = c.resolvedName.length() > 0 ? c.resolvedName : c.cityName;
      temp.lastUpdate = t;
      // The rain forecast comes from a request that may fail on its own: keep
      // the previous one, which is timestamped and expires by itself
      if (temp.rain.count == 0)
        temp.rain = c.data.rain;
      xSemaphoreTake(dataMutex, portMAX_DELAY);
      c.data = temp;
      c.lastUpdate = t;
      c.hasData = true;
      xSemaphoreGive(dataMutex);
      c.failCount = 0;
      Serial.println("NETWORK: Weather Update Success");
      if (idx == 0)
        LedController::update(temp); // LED tracks the primary city
    } else {
      if (c.failCount < 255)
        c.failCount++;
      c.nextAttempt = t + backoffMs(c.failCount);
      Serial.printf("NETWORK: Weather Update Failed, retry in %us\n",
                    backoffMs(c.failCount) / 1000);
    }

    // Publish if visible, also on failure: clears the yellow dot and, on
    // boot, replaces the loading screen with the (placeholder) weather screen.
    if (idx == GuiController::getCityIndex())
      publishVisibleCity();
  };

  auto fetchBus = [&](int idx) {
    BusStopCache &b = busCaches[idx];
    Serial.printf("NETWORK: Updating Bus Stop %s...\n", b.id.c_str());

    currentUpdatingBusIndex = idx;
    if (idx == GuiController::getBusIndex()) {
      busStatusChanged = true;        // Signal UI
      vTaskDelay(pdMS_TO_TICKS(50)); // Let the UI paint the yellow dot
    }

    BusData temp;
    bool ok = BusService::updateBusTimes(temp, b.id, appId, appKey);
    currentUpdatingBusIndex = -1;

    uint32_t t = stamp();
    if (ok) {
      // An empty "no buses" response carries no stop name; keep the old one.
      if (temp.stopName.isEmpty())
        temp.stopName = b.data.stopName;
      // With more buses than rows, the ones too close to reach on foot make
      // way for later ones.
      const int walkSeconds = NetworkManager::getWalkMinutes(idx) * 60;
      while (temp.arrivals.size() > (size_t)BusView::MAX_ROWS &&
             temp.arrivals.front().seconds < walkSeconds)
        temp.arrivals.erase(temp.arrivals.begin());
      temp.lastUpdate = t;
      xSemaphoreTake(dataMutex, portMAX_DELAY);
      b.data = temp;
      b.lastUpdate = t;
      b.hasData = true;
      xSemaphoreGive(dataMutex);
      b.failCount = 0;
      Serial.println("NETWORK: Bus Update Success");
    } else {
      if (b.failCount < 255)
        b.failCount++;
      b.nextAttempt = t + backoffMs(b.failCount);
      Serial.printf("NETWORK: Bus Update Failed, retry in %us\n",
                    backoffMs(b.failCount) / 1000);
    }

    if (idx == GuiController::getBusIndex())
      publishVisibleBus(); // Also on failure, to clear the yellow dot
  };

  uint32_t lastStockUpdate = 0;
  bool stocksFetchedOnce = false;
  bool stocksForced = false; // Long press on the stock screen

  auto fetchStocks = [&]() {
    Serial.println("NETWORK: Updating Stocks...");
    isUpdatingStock = true;
    std::vector<StockItem> items = StockService::getQuotes(stockSymbols);
    isUpdatingStock = false;

    // A failed symbol keeps its previous quote, marked as old. Only this task
    // writes stockData, so it can be read without the mutex.
    bool anyFetched = false;
    for (StockItem &item : items) {
      if (item.isValid) {
        anyFetched = true;
        continue;
      }
      for (const StockItem &old : stockData)
        if (old.isValid && old.symbol == item.symbol) {
          item = old;
          item.isStale = true;
          break;
        }
    }

    xSemaphoreTake(dataMutex, portMAX_DELAY);
    if (anyFetched || !stockData.empty())
      stockData = items;
    if (anyFetched)
      stockLastUpdateTime = stamp();
    stockDataUpdated = true; // Also on failure, to refresh the status
    xSemaphoreGive(dataMutex);

    lastStockUpdate = millis();
    stocksFetchedOnce = true;
    stocksForced = false;
  };

  // --- SCHEDULING ---

  auto dueCity = [](uint32_t now) -> int {
    int selected = GuiController::getCityIndex();
    for (size_t i = 0; i < cityCaches.size(); i++) {
      const CityWeatherCache &c = cityCaches[i];
      uint32_t interval = (i == 0 || (int)i == selected)
                              ? WEATHER_REFRESH_MS
                              : WEATHER_BACKGROUND_REFRESH_MS;
      bool stale = !c.hasData || now - c.lastUpdate > interval;
      if (stale && (c.failCount == 0 || timeReached(now, c.nextAttempt)))
        return i;
    }
    return -1;
  };

  auto dueBus = [](uint32_t now) -> int {
    // Only the stop on screen is kept fresh. The others load once, for their
    // name and a first list; entering the Bus app or switching stop fetches.
    bool busVisible = GuiController::isBusScreenActive();
    int visibleStop = GuiController::getBusIndex();
    for (size_t i = 0; i < busCaches.size(); i++) {
      const BusStopCache &b = busCaches[i];
      bool onScreen = busVisible && (int)i == visibleStop;
      bool stale =
          !b.hasData || (onScreen && now - b.lastUpdate > BUS_REFRESH_MS);
      if (stale && (b.failCount == 0 || timeReached(now, b.nextAttempt)))
        return i;
    }
    return -1;
  };

  // User-driven requests jump the queue (and ignore backoff once)
  int priorityCity = -1;
  int priorityBus = -1;
  uint32_t lastRequestMs = 0;
  bool requestedOnce = false;

  // --- MAIN LOOP ---
  bool wasOffline = false;

  for (;;) {
    esp_task_wdt_reset();
    NetworkManager::handleClient();
    uint32_t now = millis();

    // WiFi: keep reconnecting. While offline, make no requests (so failures
    // don't pile up backoff); once back, everything stale refreshes.
    bool online = NetworkManager::maintainWiFi();
    if (!online) {
      wasOffline = true;
    } else if (wasOffline) {
      wasOffline = false;
      for (auto &c : cityCaches)
        c.failCount = 0;
      for (auto &b : busCaches)
        b.failCount = 0;
      Serial.println("NETWORK: back online, refreshing stale data");
    }

    // Low memory only holds back the requests in step 2
    bool lowHeap = ESP.getFreeHeap() < 65000;
    static uint32_t lastLowHeapLog = 0;
    if (lowHeap && (lastLowHeapLog == 0 || now - lastLowHeapLog > 5000)) {
      lastLowHeapLog = now;
      Serial.printf("NETWORK: low heap %u, delaying updates\n",
                    ESP.getFreeHeap());
    }

    // 1. UI switches. The UI already shows the cached data; decide here
    //    whether it needs a refresh. Clear the flag before reading the index:
    //    the UI sets them the other way round, so no switch is missed.
    bool cityChanged = GuiController::consumeCityChanged();
    int targetCity = GuiController::getCityIndex();
    if (cityChanged && targetCity >= 0 &&
        targetCity < (int)cityCaches.size()) {
      const CityWeatherCache &c = cityCaches[targetCity];
      if (!c.hasData || now - c.lastUpdate > WEATHER_SWITCH_STALE_MS)
        priorityCity = targetCity;
    }
    // Long press on the weather screen: refresh the visible city now
    if (manualWeatherTrigger.exchange(false) && targetCity >= 0 &&
        targetCity < (int)cityCaches.size())
      priorityCity = targetCity;
    // Long press on the stock screen
    if (manualStockTrigger.exchange(false))
      stocksForced = true;

    bool stopChanged = GuiController::consumeBusStationChanged();
    int targetBus = GuiController::getBusIndex();
    bool busValid = targetBus >= 0 && targetBus < (int)busCaches.size();
    if (stopChanged && busValid) {
      const BusStopCache &b = busCaches[targetBus];
      if (!b.hasData || now - b.lastUpdate > BUS_REFRESH_MS)
        priorityBus = targetBus;
    }
    // Entering the Bus app forces a refresh, unless the stop was just
    // refreshed (e.g. by the visible-stop poll that also starts on entry)
    if (manualBusTrigger.exchange(false) && busValid) {
      const BusStopCache &b = busCaches[targetBus];
      if (!b.hasData || now - b.lastUpdate > BUS_JUST_REFRESHED_MS)
        priorityBus = targetBus;
    }

    // 2. At most one network request per MIN_REQUEST_GAP_MS.
    if (online && !lowHeap &&
        (!requestedOnce || now - lastRequestMs >= MIN_REQUEST_GAP_MS)) {
      bool requested = true;
      int idx;
      if (priorityCity >= 0) {
        idx = priorityCity;
        priorityCity = -1;
        fetchCity(idx);
      } else if (priorityBus >= 0) {
        idx = priorityBus;
        priorityBus = -1;
        fetchBus(idx);
      } else if ((idx = dueCity(now)) >= 0) {
        fetchCity(idx);
      } else if ((idx = dueBus(now)) >= 0) {
        fetchBus(idx);
      } else if (stockSymbols.length() > 0 &&
                 (stocksForced || !stocksFetchedOnce ||
                  now - lastStockUpdate > STOCK_REFRESH_MS)) {
        fetchStocks();
      } else {
        requested = false;
      }

      if (requested) {
        lastRequestMs = millis(); // Gap counts from the end of the request
        requestedOnce = true;
      }
    }

    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
