#ifndef STOCK_SERVICE_H
#define STOCK_SERVICE_H

#include <Arduino.h>
#include <vector>

struct StockItem {
  String symbol;
  String currency; // ISO code from Yahoo, e.g. "USD", "EUR"
  float price = 0;
  float changePercent = 0;
  bool isValid = false; // False: no quote received yet
  bool isStale = false; // Last fetch failed; these are the previous figures
};

class StockService {
public:
  // One item per symbol, in order; isValid is false where the request failed
  static std::vector<StockItem> getQuotes(const String &symbols);
};

#endif
