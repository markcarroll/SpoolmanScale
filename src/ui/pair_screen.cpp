#include "ui/pair_screen.h"

#include <lvgl.h>

#include <Arduino.h>

#include "extra/libs/qrcode/lv_qrcode.h"

#include "app/app_state.h"
#include "app/backend_switch.h"
#include "app/deferred_actions.h"
#include "hardware/sd_logger.h"
#include "lang.h"
#include "services/backend.h"
#include "services/backend_profiles.h"
#include "services/device_pair.h"
#include "ui/theme.h"
#include "ui_common.h"

// The panel, as every overlay of this firmware.
#define PAIR_SCR_W        480
#define PAIR_SCR_H        320
#define PAIR_TITLE_Y       12
// The QR code on its white ground at the left, the lines to read at the right.
#define PAIR_QR_FRAME_X    20
#define PAIR_QR_FRAME_Y    52
#define PAIR_QR_FRAME_PX  176
#define PAIR_QR_CODE_PX   156
#define PAIR_TEXT_X       212
#define PAIR_TEXT_W       252
#define PAIR_SCAN_Y        56
#define PAIR_PAGE_Y        80
#define PAIR_ENTER_Y      112
#define PAIR_CODE_Y       136
#define PAIR_STATE_Y      186
#define PAIR_BTN_X         16
#define PAIR_BTN_W        448
#define PAIR_BTN_Y        (PAIR_SCR_H - UI_POPUP_BTN_H - 12)

static lv_obj_t *scr_pair   = nullptr;
static lv_obj_t *lbl_scan   = nullptr;
static lv_obj_t *lbl_page   = nullptr;
static lv_obj_t *lbl_enter  = nullptr;
static lv_obj_t *lbl_code   = nullptr;
static lv_obj_t *lbl_state  = nullptr;
static lv_obj_t *qr_frame   = nullptr;
static bool            cancel_hit = false;
static DevicePairState shown      = DPS_IDLE;

static lv_obj_t* pairLabel(const lv_font_t *font, uint32_t colour, int y) {
  lv_obj_t *l = lv_label_create(scr_pair);
  lv_label_set_text(l, "");
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(l, PAIR_TEXT_W);
  lv_obj_set_pos(l, PAIR_TEXT_X, y);
  return l;
}

static void buildCancel() {
  lv_obj_t *btn = lv_btn_create(scr_pair);
  lv_obj_set_size(btn, PAIR_BTN_W, UI_POPUP_BTN_H);
  lv_obj_set_pos(btn, PAIR_BTN_X, PAIR_BTN_Y);
  lv_obj_set_style_radius(btn, UI_RADIUS_BTN, 0);
  lv_obj_set_style_shadow_width(btn, 0, 0);
  lv_obj_add_event_cb(btn, [](lv_event_t *e) {
    (void)e;
    cancel_hit = true;
  }, LV_EVENT_CLICKED, NULL);
  lv_obj_t *l = lv_label_create(btn);
  lv_label_set_text(l, T(STR_CANCEL));
  lv_obj_set_style_text_font(l, UI_FONT_TITLE, 0);
  lv_obj_center(l);
  styleLeaveButton(btn);
}

static void buildPairScreen(uint8_t profile) {
  scr_pair = lv_obj_create(lv_scr_act());
  lv_obj_set_size(scr_pair, PAIR_SCR_W, PAIR_SCR_H);
  lv_obj_set_pos(scr_pair, 0, 0);
  lv_obj_set_style_bg_color(scr_pair, lv_color_hex(UI_COL_GROUND), 0);
  lv_obj_set_style_bg_opa(scr_pair, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(scr_pair, 0, 0);
  lv_obj_set_style_radius(scr_pair, 0, 0);
  lv_obj_set_style_pad_all(scr_pair, 0, 0);
  lv_obj_clear_flag(scr_pair, LV_OBJ_FLAG_SCROLLABLE);
  // Swallows touches meant for the screen underneath.
  lv_obj_add_flag(scr_pair, LV_OBJ_FLAG_CLICKABLE);

  char title[64];
  snprintf(title, sizeof(title), T(STR_PAIR_TITLE), backendProfileNameOf(profile));
  lv_obj_t *t = lv_label_create(scr_pair);
  lv_label_set_text(t, title);
  lv_obj_set_style_text_font(t, UI_FONT_TITLE, 0);
  lv_obj_set_style_text_color(t, lv_color_hex(UI_COL_ACCENT), 0);
  lv_obj_align(t, LV_ALIGN_TOP_MID, 0, PAIR_TITLE_Y);

  lbl_scan  = pairLabel(UI_FONT_SMALL, UI_COL_INK_2, PAIR_SCAN_Y);
  lbl_page  = pairLabel(UI_FONT_SMALL, UI_COL_ACCENT, PAIR_PAGE_Y);
  lbl_enter = pairLabel(UI_FONT_SMALL, UI_COL_INK_2, PAIR_ENTER_Y);
  lbl_code  = pairLabel(UI_FONT_ICON, UI_COL_INK, PAIR_CODE_Y);
  lbl_state = pairLabel(UI_FONT_SMALL, UI_COL_INK_SOFT, PAIR_STATE_Y);
  lv_label_set_text(lbl_state, T(STR_PAIR_ASKING));
  buildCancel();
}

// The service's page without its scheme: what a person types.
static const char* pageToRead(const char* url) {
  if (!strncmp(url, "https://", 8)) return url + 8;
  if (!strncmp(url, "http://", 7))  return url + 7;
  return url;
}

static void showCode() {
  lv_obj_t *frame = lv_obj_create(scr_pair);
  qr_frame = frame;
  lv_obj_set_size(frame, PAIR_QR_FRAME_PX, PAIR_QR_FRAME_PX);
  lv_obj_set_pos(frame, PAIR_QR_FRAME_X, PAIR_QR_FRAME_Y);
  lv_obj_set_style_bg_color(frame, lv_color_hex(UI_COL_QR_LIGHT), 0);
  lv_obj_set_style_border_width(frame, 0, 0);
  lv_obj_set_style_radius(frame, UI_RADIUS_BOX, 0);
  lv_obj_set_style_pad_all(frame, 0, 0);
  lv_obj_clear_flag(frame, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(frame, LV_OBJ_FLAG_CLICKABLE);
  const char* url = devicePairUrl();
  lv_obj_t *qr = lv_qrcode_create(frame, PAIR_QR_CODE_PX, lv_color_hex(UI_COL_QR_DARK),
                                  lv_color_hex(UI_COL_QR_LIGHT));
  if (!qr) {
    logSD("Pair: no room for the QR code in the LVGL pool");
  } else {
    if (lv_qrcode_update(qr, url, strlen(url)) != LV_RES_OK) logSD("Pair: QR code update failed");
    lv_obj_center(qr);
  }
  lv_label_set_text(lbl_scan, T(STR_PAIR_SCAN));
  lv_label_set_text(lbl_page, pageToRead(devicePairPage()));
  lv_label_set_text(lbl_enter, T(STR_PAIR_ENTER));
  lv_label_set_text(lbl_code, devicePairCode());
  lv_label_set_text(lbl_state, T(STR_PAIR_WAITING));
}

// A code that is no longer good comes off the screen with its QR code.
static void showEnd(int str) {
  if (qr_frame) { lv_obj_del(qr_frame); qr_frame = nullptr; }
  lv_label_set_text(lbl_scan, "");
  lv_label_set_text(lbl_page, "");
  lv_label_set_text(lbl_enter, "");
  lv_label_set_text(lbl_code, "");
  lv_label_set_text(lbl_state, T(str));
  lv_obj_set_style_text_color(lbl_state, lv_color_hex(UI_COL_WARN), 0);
}

void closePairScreen() {
  if (!scr_pair) return;
  devicePairStop();
  lv_obj_del(scr_pair);
  qr_frame   = nullptr;
  scr_pair   = nullptr;
  lbl_scan   = nullptr;
  lbl_page   = nullptr;
  lbl_enter  = nullptr;
  lbl_code   = nullptr;
  lbl_state  = nullptr;
  cancel_hit = false;
  shown      = DPS_IDLE;
}

// The access goes where a typed key would: to the active profile at once, to
// another one into its own keys, and the loop then switches to that profile.
// Read back afterwards: the two stores answer true also when NVS refused.
static bool storeAccess(uint8_t profile, const char* token) {
  if (backendProfileIsOnline() && backendProfileId() == profile) {
    return backendApplyAuth(SM_AUTH_BEARER, "", token) && spoolmanAuthActive();
  }
  if (!backendProfileStoreOnline(profile, "", SM_AUTH_BEARER, "", token)) return false;
  if (!backendProfileHasSecret(profile)) return false;
  pending_backend_profile = profile;
  pair_switch_pending = true;
  return true;
}

static void finishPairing() {
  const uint8_t profile = devicePairProfile();
  char token[SM_SECRET_MAX_LEN + 1];
  const bool stored = devicePairTakeToken(token, sizeof(token)) && storeAccess(profile, token);
  memset(token, 0, sizeof(token));
  devicePairStop();
  if (!stored) {
    logSDf("Pair: the access of %s could not be stored", backendProfile(profile).key);
    showEnd(STR_PAIR_NOT_STORED);
    return;
  }
  closePairScreen();
  // The backend page under this screen shows the key as it was.
  if (scr_backend && !lv_obj_has_flag(scr_backend, LV_OBJ_FLAG_HIDDEN)) show_backend_pending = true;
}

void showPairScreen(uint8_t profile) {
  if (scr_pair) return;
  logSDf("SHOW: PairScreen (%s)", backendProfile(profile).key);
  devicePairStop();
  buildPairScreen(profile);
  shown = DPS_ASKING;
  if (!devicePairStart(profile)) showEnd(STR_PAIR_FAILED);
}

void pairScreenTick() {
  if (!scr_pair) return;
  if (cancel_hit) {
    logSD("BTN: PairScreen -> Cancel");
    closePairScreen();
    return;
  }
  const DevicePairState now = devicePairState();
  if (now == shown) return;
  shown = now;
  switch (now) {
    case DPS_WAITING: showCode(); break;
    case DPS_DONE:    finishPairing(); break;
    case DPS_DENIED:  showEnd(STR_PAIR_DENIED); break;
    case DPS_EXPIRED: showEnd(STR_PAIR_EXPIRED); break;
    case DPS_FAILED:  showEnd(STR_PAIR_FAILED); break;
    case DPS_TOO_MANY: showEnd(STR_PAIR_TOO_MANY); break;
    case DPS_NO_ROOM:  showEnd(STR_PAIR_NO_ROOM); break;
    default: break;
  }
}
