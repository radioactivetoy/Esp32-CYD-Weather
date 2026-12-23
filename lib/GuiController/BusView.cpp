#include "BusView.h"
#include "DataManager.h"
#include "GuiController.h"
#include "NetworkManager.h"
#include "Theme.h"
#include <cstdio>

LV_FONT_DECLARE(lv_font_montserrat_14);
LV_FONT_DECLARE(lv_font_montserrat_16);
LV_FONT_DECLARE(lv_font_montserrat_20);

// --- Live ETA countdown ---
// Arrival times are fetched every ~60s; in between, tick() counts the visible
// labels down from the fetch time. The pointers belong to liveScreen and are
// dropped when LVGL deletes that screen (auto_del after a screen change).
static const int MAX_ROWS = BusView::MAX_ROWS;
static lv_obj_t *liveLabels[MAX_ROWS];
static int liveSeconds[MAX_ROWS];
static lv_obj_t *liveDests[MAX_ROWS];
static lv_obj_t *liveHints[MAX_ROWS]; // "Leave now"; only with a walking time
static int liveWalkSeconds = 0;       // Walk to the stop; 0: not set
static int liveCount = 0;
static lv_obj_t *liveScreen = nullptr;
static uint32_t liveFetchedAt = 0;
static lv_obj_t *liveMessage = nullptr; // Shown while no row is visible

// Without new data a bus leaves the list this long after its arrival time,
// and the message says so once the data is this old (normal refresh: 60 s).
static const int EXPIRE_S = 60;
static const uint32_t NO_LIVE_DATA_MS = 90000;

static void onBusScreenDeleted(lv_event_t *e) {
  if (lv_event_get_target(e) == liveScreen) {
    BusView::forgetLiveLabels();
  }
}

// Seconds left for an arrival, accounting for time since the fetch; negative
// once the arrival time has passed
static int remainingSeconds(int secondsAtFetch) {
  int elapsed = liveFetchedAt ? (int)((millis() - liveFetchedAt) / 1000) : 0;
  return secondsAtFetch - elapsed;
}

static void setHidden(lv_obj_t *obj, bool hidden) {
  if (hidden)
    lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
  else
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

// "No buses right now." or, when the data is old, since when there is none
static void setNoRowsText(lv_obj_t *label) {
  uint32_t ageMs = millis() - liveFetchedAt;
  if (ageMs <= NO_LIVE_DATA_MS) {
    lv_label_set_text(label, "No buses right now.");
    return;
  }
  time_t now = time(nullptr);
  if (now < 1700000000) { // Clock not set
    lv_label_set_text(label, "No live data.\nRetrying soon.");
    return;
  }
  time_t at = now - (time_t)(ageMs / 1000);
  struct tm tmAt;
  localtime_r(&at, &tmAt);
  char buf[48];
  strftime(buf, sizeof(buf), "No live data since %H:%M.\nRetrying soon.", &tmAt);
  lv_label_set_text(label, buf);
}

// Colour only when it matters: now / within 2 / within 5 minutes
static uint32_t urgencyColor(int seconds, uint32_t normal) {
  int mins = seconds / 60;
  if (seconds < 60)
    return Theme::ALERT;
  if (mins <= 2)
    return 0xFF9900;
  if (mins <= 5)
    return Theme::WARN;
  return normal;
}

static void setTextColor(lv_obj_t *label, uint32_t color) {
  lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
}

static void setEtaLabel(lv_obj_t *label, int seconds) {
  char buf[16];
  if (seconds < 60)
    snprintf(buf, sizeof(buf), "Due");
  else
    snprintf(buf, sizeof(buf), "%d min", seconds / 60);
  lv_label_set_text(label, buf);
}

// When to set off for the bus in this row. The urgency colour moves from the
// arrival time to this line; a bus that can't be reached any more is dimmed.
static void setLeaveHint(int row, int seconds) {
  int spare = seconds - liveWalkSeconds;
  bool missed = spare < 0;
  char buf[24];
  if (missed)
    snprintf(buf, sizeof(buf), "Too late");
  else if (spare < 60)
    snprintf(buf, sizeof(buf), "Leave now");
  else
    snprintf(buf, sizeof(buf), "Leave in %d min", spare / 60);
  lv_label_set_text(liveHints[row], buf);

  setTextColor(liveHints[row], missed ? Theme::TEXT_DIM
                                      : urgencyColor(spare, Theme::TEXT_DIM));
  uint32_t rowColor = missed ? Theme::TEXT_DIM : Theme::TEXT;
  setTextColor(liveLabels[row], rowColor);
  setTextColor(liveDests[row], rowColor);
}

void BusView::updateEtas(const BusData &data) {
  if (!liveScreen)
    return;
  // Rows match data.arrivals in order (GuiController checked the layout)
  int n = min(liveCount, (int)data.arrivals.size());
  for (int i = 0; i < n; i++)
    liveSeconds[i] = data.arrivals[i].seconds;
  liveFetchedAt = data.lastUpdate;
  tick();
}

void BusView::forgetLiveLabels() {
  liveScreen = nullptr;
  liveCount = 0;
  liveMessage = nullptr;
}

void BusView::tick() {
  if (!liveScreen)
    return;
  int visible = 0;
  for (int i = 0; i < liveCount; i++) {
    int seconds = remainingSeconds(liveSeconds[i]);
    bool gone = seconds < -EXPIRE_S;
    setHidden(lv_obj_get_parent(liveLabels[i]), gone); // The whole row
    if (gone)
      continue;
    visible++;
    setEtaLabel(liveLabels[i], seconds);
    if (liveWalkSeconds > 0)
      setLeaveHint(i, seconds);
    else
      setTextColor(liveLabels[i], urgencyColor(seconds, Theme::TEXT));
  }
  if (liveMessage) {
    setHidden(liveMessage, visible > 0);
    if (visible == 0)
      setNoRowsText(liveMessage);
  }
}

lv_color_t BusView::getBusLineColor(const String &line, lv_color_t &textColor) {
  textColor = lv_color_hex(0xFFFFFF);

  if (line.startsWith("H"))
    return lv_color_hex(0x002E6E);
  else if (line.startsWith("V"))
    return lv_color_hex(0x6FA628);
  else if (line.startsWith("D"))
    return lv_color_hex(0x8956A0);
  else if (line.startsWith("X"))
    return lv_color_hex(0x000000);
  else if (line.startsWith("N"))
    return lv_color_hex(0x002E6E);
  else if (line.length() <= 3 && line.toInt() != 0)
    return lv_color_hex(0xCC0000);

  return lv_color_hex(0xCC0000);
}

void BusView::show(const BusData &data, int anim) {
  GuiController::currentApp = GuiController::APP_BUS;
  Serial.println("BusView: Start Show");

  lv_obj_t *new_scr = lv_obj_create(NULL);
  if (!new_scr) {
    Serial.println("BusView: Screen create failed (out of mem)");
    return;
  }
  Serial.println("BusView: Screen Created");
  lv_obj_clean(new_scr);
  lv_obj_clear_flag(new_scr, LV_OBJ_FLAG_SCROLLABLE); // Leaves swipes to gestures

  // Take over the live countdown; the previous screen's labels are dropped
  liveScreen = new_scr;
  liveCount = 0;
  liveMessage = nullptr;
  liveFetchedAt = data.lastUpdate;
  liveWalkSeconds = data.walkMinutes * 60;
  lv_obj_add_event_cb(new_scr, onBusScreenDeleted, LV_EVENT_DELETE, NULL);

  lv_obj_add_event_cb(new_scr, GuiController::handleGesture, LV_EVENT_GESTURE,
                      NULL);
  lv_obj_add_event_cb(new_scr, GuiController::handleScreenClick,
                      LV_EVENT_SHORT_CLICKED, NULL); // Not after a long press

  lv_obj_set_style_bg_color(new_scr, lv_color_hex(Theme::BG), 0);
  lv_obj_set_style_bg_opa(new_scr, LV_OPA_COVER, 0);

  // Header: stop name (or code until the name is known), dots per stop
  String title = data.stopName.length() > 0 ? data.stopName
                                            : String("Stop ") + data.stopCode;
  lv_obj_t *header =
      GuiController::createHeader(new_scr, title.c_str(),
                                  GuiController::busStopCount,
                                  GuiController::getBusIndex());
  // Long press: body = refresh now, header = device info
  GuiController::attachLongPress(new_scr, header);

  char buf[48];
  if (data.walkMinutes > 0) // No room for the tap hint too; the dots remain
    snprintf(buf, sizeof(buf), "Stop %s \xC2\xB7 %d min walk",
             data.stopCode.c_str(), data.walkMinutes);
  else if (GuiController::busStopCount > 1)
    snprintf(buf, sizeof(buf), "Stop %s \xC2\xB7 tap for next stop",
             data.stopCode.c_str());
  else
    snprintf(buf, sizeof(buf), "Stop %s", data.stopCode.c_str());
  lv_obj_t *sub = Theme::subtitle(new_scr, buf);
  lv_obj_set_style_text_font(sub, &Fonts::text14, 0); // "·"

  lv_obj_t *list = Theme::list(new_scr, Theme::CONTENT_Y);

  auto addMessage = [list](const char *msg) {
    lv_obj_t *lbl = Theme::label(list, msg, &Theme::body, Theme::TEXT_DIM);
    lv_obj_set_width(lbl, LV_PCT(100));
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(lbl, 70, 0);
    return lbl;
  };

  if (data.lastUpdate == 0) {
    const char *msg;
    if (DataManager::isBusUpdating(GuiController::getBusIndex()))
      msg = "Fetching arrivals...";
    else if (NetworkManager::getAppId().isEmpty() ||
             NetworkManager::getAppKey().isEmpty())
      msg = "TMB App ID / Key not set.\nAdd them in the web settings.";
    else
      msg = "Can't reach TMB.\nCheck the App ID / Key.\nRetrying soon.";
    addMessage(msg);
  } else {
    int idx = 0;
    for (const auto &arr : data.arrivals) {
      if (idx >= MAX_ROWS)
        break;

      lv_obj_t *row = Theme::row(list, 40);

      // Line badge in TMB's colours (the colour means something here)
      lv_color_t txtCol;
      lv_color_t badgeCol = getBusLineColor(arr.line, txtCol);
      lv_obj_t *badge = Theme::plainBox(row);
      lv_obj_set_size(badge, 40, 24);
      lv_obj_set_style_radius(badge, 4, 0);
      lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(badge, badgeCol, 0);
      lv_obj_t *lineLbl = lv_label_create(badge);
      lv_label_set_text(lineLbl, arr.line.c_str());
      lv_obj_set_style_text_color(lineLbl, txtCol, 0);
      lv_obj_set_style_text_font(lineLbl, &lv_font_montserrat_14, 0);
      lv_obj_center(lineLbl);

      // Destination, with the "leave now" line below it when there is one
      lv_obj_t *texts = Theme::plainBox(row);
      lv_obj_set_height(texts, LV_SIZE_CONTENT);
      lv_obj_set_flex_grow(texts, 1);
      lv_obj_set_flex_flow(texts, LV_FLEX_FLOW_COLUMN);
      // "Leave in 17 min" is a few pixels too wide; let it use the row's gap
      lv_obj_add_flag(texts, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
      lv_obj_t *dest = Theme::label(
          texts, GuiController::sanitize(arr.destination).c_str(),
          &Fonts::text16, Theme::TEXT); // Accents: "Plaça"
      lv_obj_set_width(dest, LV_PCT(100));
      lv_label_set_long_mode(dest, LV_LABEL_LONG_SCROLL_CIRCULAR);

      lv_obj_t *timeLbl = lv_label_create(row);
      lv_obj_set_width(timeLbl, 58);
      lv_obj_set_style_text_align(timeLbl, LV_TEXT_ALIGN_RIGHT, 0);
      lv_obj_set_style_text_font(timeLbl, &Theme::body, 0);
      // No opacity pulse here: an LV_ANIM_REPEAT_INFINITE anim on a child
      // can fire after auto_del frees the old screen.
      liveDests[liveCount] = dest;
      if (liveWalkSeconds > 0)
        liveHints[liveCount] =
            Theme::label(texts, "", &Theme::small, Theme::TEXT_DIM);
      liveLabels[liveCount] = timeLbl;
      liveSeconds[liveCount] = arr.seconds;
      liveCount++;

      idx++;
    }
    liveMessage = addMessage("");
    tick(); // Fills in the ETAs; the message shows only when no row does
  }

  lv_scr_load_anim_t anim_type = LV_SCR_LOAD_ANIM_NONE;
  if (anim == 1)
    anim_type = LV_SCR_LOAD_ANIM_MOVE_LEFT;
  else if (anim == 2)
    anim_type = LV_SCR_LOAD_ANIM_MOVE_BOTTOM;
  else if (anim == -2)
    anim_type = LV_SCR_LOAD_ANIM_MOVE_TOP;

  lv_scr_load_anim(new_scr, anim_type, (anim == 0) ? 0 : 300, 0, true);
}
