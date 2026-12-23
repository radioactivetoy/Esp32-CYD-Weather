#pragma once

#include "WeatherService.h"
#include "lvgl.h"
#include "weather_icons.h"
#include <Arduino.h>

class WeatherView {
public:
  static void show(const WeatherData &data, int anim, int forecastMode);

  // The rain line on the current-weather screen counts down with the clock:
  // true once what is on screen no longer matches.
  static bool rainLineOutdated(const WeatherData &data);

private:
  static RainOutlook shownRain;
  static lv_obj_t *createWeatherIcon(lv_obj_t *parent, int code, bool isNight);
  static const char *getWeatherDesc(int code);
  static void formatDate(const char *input, char *output);
};
