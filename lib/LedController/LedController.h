#pragma once

#include "WeatherService.h"
#include <Arduino.h>

class LedController {
public:
  // colorTest: flash red, green and blue once (skipped at night / LED off)
  static void begin(bool colorTest);
  // Choose the colour for this forecast. Called by the network task; apply()
  // lights the LED.
  static void update(const WeatherData &list);
  // Call every loop: shows the chosen colour, or nothing while the screen is
  // off at night. Only this writes the pins, so the two tasks can't clash.
  static void apply(bool screenOn);

private:
  static void setRGB(uint8_t r, uint8_t g, uint8_t b); // 0-255
  static void write(uint32_t levels);
  static bool isRain(int code);
};
