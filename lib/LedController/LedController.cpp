#include "LedController.h"
#include "NetworkManager.h"
#include <atomic>

// CYD RGB LED Pins (Active LOW on many boards, let's assume Active LOW)
// R=4, G=16, B=17
#define PIN_RED 4
#define PIN_GREEN 16
#define PIN_BLUE 17

// Wanted colour as 0xRRGGBB, already scaled to the brightness setting
static std::atomic<uint32_t> wanted{0};

void LedController::begin(bool colorTest) {
  pinMode(PIN_RED, OUTPUT);
  pinMode(PIN_GREEN, OUTPUT);
  pinMode(PIN_BLUE, OUTPUT);

  // Turn off (assuming Active LOW, HIGH is off)
  digitalWrite(PIN_RED, HIGH);
  digitalWrite(PIN_GREEN, HIGH);
  digitalWrite(PIN_BLUE, HIGH);

  if (!colorTest)
    return;
  Serial.println("LED: Test RED...");
  write(0x200000);
  delay(500);
  Serial.println("LED: Test GREEN...");
  write(0x002000);
  delay(500);
  Serial.println("LED: Test BLUE...");
  write(0x000020);
  delay(500);
  Serial.println("LED: Test OFF...");
  write(0);
  delay(200);
}

void LedController::setRGB(uint8_t r, uint8_t g, uint8_t b) {
  // Dimming Logic: Scale down input 0-255 based on preference
  int divisor = 8; // Default Medium (12%)
  String bright = NetworkManager::getLedBrightness();
  if (bright == "high")
    divisor = 1; // 100%
  else if (bright == "low")
    divisor = 32; // ~3%
  else if (bright == "off")
    divisor = 256; // Every channel ends up 0
  // else medium or unknown -> 8

  wanted = ((uint32_t)(r / divisor) << 16) | ((uint32_t)(g / divisor) << 8) |
           (uint32_t)(b / divisor);
}

void LedController::write(uint32_t levels) {
  // Active Low: 255 = OFF, 0 = Full ON
  analogWrite(PIN_RED, 255 - ((levels >> 16) & 0xFF));
  analogWrite(PIN_GREEN, 255 - ((levels >> 8) & 0xFF));
  analogWrite(PIN_BLUE, 255 - (levels & 0xFF));
}

void LedController::apply(bool screenOn) {
  static uint32_t shown = 0; // begin() leaves the LED off
  uint32_t levels = screenOn ? wanted.load() : 0;
  if (levels == shown)
    return;
  shown = levels;
  write(levels);
}

bool LedController::isRain(int code) { return (code >= 51); }

void LedController::update(const WeatherData &data) {
  Serial.printf("LED: Check Weather Code=%d\n", data.currentWeatherCode);

  // 1. Red: Raining NOW
  if (isRain(data.currentWeatherCode)) {
    Serial.println("LED: Condition RED (Walking in Rain)");
    setRGB(255, 0, 0); // RED
    return;
  }

  // Slots are 1h apart with Open-Meteo but 3h apart with OWM, so work in
  // hours ahead rather than slot indices. Open-Meteo slot 0 is the current
  // hour (already covered above); OWM slot 0 is the next 0-3h window.
  int step = data.hourlyStepHours > 0 ? data.hourlyStepHours : 1;
  int first = (step == 1) ? 1 : 0;

  // 2. Orange: Rain expected within ~2 hours
  for (int i = first; i < 24 && i * step <= 2; i++) {
    if (isRain(data.hourly[i].weatherCode)) {
      Serial.printf("LED: Condition ORANGE (Rain in ~%dh)\n", i * step);
      setRGB(255, 60, 0); // ORANGE (Reduced Green for better contrast vs Red)
      return;
    }
  }

  // 3. Blue: Rain expected later (up to ~14 hours ahead)
  for (int i = first; i < 24 && i * step < 15; i++) {
    if (i * step <= 2)
      continue;
    if (isRain(data.hourly[i].weatherCode)) {
      Serial.println("LED: Condition BLUE (Rain later)");
      setRGB(0, 0, 255); // BLUE (Replaces Yellow for better visibility)
      return;
    }
  }

  // 4. Green: No rain expected
  Serial.println("LED: Condition GREEN (Clear)");
  setRGB(0, 255, 0); // GREEN
}
