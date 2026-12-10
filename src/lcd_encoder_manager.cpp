#include <lcd_encoder_manager.h>

#define LCD_RS 32
#define LCD_EN 13
#define LCD_D4 33
#define LCD_D5 25
#define LCD_D6 26
#define LCD_D7 27
#define LCD_COLS 20
#define LCD_ROWS 4

#define ENC_CLK 19
#define ENC_DT 18
#define ENC_SW 17

#define ENC_DEBOUNCE_US 1000
#define FEEDBACK_MS 600
#define REFRESH_MS 500
#define MARQUEE_HOLD_MS 1200
#define MARQUEE_STEP_MS 350
#define TEXT_LEN 96
#define NUM_TOP_ITEMS 3

static const char *COMMANDS[] = {"Green LED On", "Red LED On", "Add PSA", "Remove PSA", "Back"};
static const char *PSA_COMMANDS[] = {"Green LED On", "Red LED On", "Remove PSA", "Back"};

#define NUM_COMMANDS (sizeof(COMMANDS) / sizeof(COMMANDS[0]))
#define NUM_PSA_COMMANDS (sizeof(PSA_COMMANDS) / sizeof(PSA_COMMANDS[0]))

static LiquidCrystal lcd(LCD_RS, LCD_EN, LCD_D4, LCD_D5, LCD_D6, LCD_D7);

static uint8_t charCursor[8] = {0x10, 0x18, 0x1C, 0x1E, 0x1C, 0x18, 0x10, 0x00};
static uint8_t charArrowU[8] = {0x04, 0x0E, 0x1F, 0x04, 0x04, 0x04, 0x04, 0x00};
static uint8_t charArrowD[8] = {0x04, 0x04, 0x04, 0x04, 0x1F, 0x0E, 0x04, 0x00};

static uint8_t menuLevel = LEVEL_TOP;
static int8_t cursorIdx = 0;
static int8_t scrollOffset = 0;
static uint8_t selectedDrawer = 0;
static uint8_t selectedTiny = 0;
static uint8_t selectedPSA = 0;
static uint8_t returnLevel = LEVEL_CONTAINERS; // where the container options go back to
static uint8_t prevLevel = LEVEL_TOP;          // where an RPC session returns to
static int8_t prevCursor = 0;
static bool needsRedraw = true;
static uint32_t lastRefreshMs = 0;

static char feedbackMsg[LCD_COLS + 1];
static bool feedbackActive = false;
static uint32_t feedbackUntil = 0;

static volatile int encDelta = 0;
static volatile uint32_t lastEncUs = 0;

static bool lastBtnState = HIGH;
static uint32_t lastBtnChange = 0;
static uint32_t btnPressTime = 0;
static bool btnHoldFired = false;

static uint8_t focusDrawer = 0xFF;
static uint8_t focusTiny = 0xFF;

struct Marquee {
  uint8_t offset;
  uint8_t maxOffset;
  uint32_t lastMs;
};
static Marquee mqHeader = {0, 0, 0};
static Marquee mqRow = {0, 0, 0};

static void IRAM_ATTR onEncoderClk() {
  uint32_t now = micros();
  // 1000us was too aggressive and merged/skipped detents on fast spins.
  if (now - lastEncUs < 300)
    return;
  lastEncUs = now;
  if (digitalRead(ENC_DT) == HIGH)
    encDelta = encDelta + 1;
  else
    encDelta = encDelta - 1;
}

// Data helpers

static bool stockMode() { return tb_isConnected() && tb_isClaimed(); }

static uint8_t flatCount() {
  uint8_t n = 0;
  for (uint8_t d = 0; d < iic_getDrawerCount(); d++)
    n += iic_getTinyCount(d);
  return n;
}

static bool flatAt(uint8_t idx, uint8_t &d, uint8_t &t) {
  for (d = 0; d < iic_getDrawerCount(); d++) {
    uint8_t c = iic_getTinyCount(d);
    if (idx < c) {
      t = idx;
      return true;
    }
    idx -= c;
  }
  return false;
}

static uint8_t flatIndexOf(uint8_t d, uint8_t t) {
  uint8_t idx = 0;
  for (uint8_t i = 0; i < d && i < iic_getDrawerCount(); i++)
    idx += iic_getTinyCount(i);
  return idx + t;
}

static uint32_t serialOf(const uint8_t *u) {
  return ((uint32_t)u[4] << 24) | ((uint32_t)u[5] << 16) | ((uint32_t)u[6] << 8) | u[7];
}

static void containerText(uint8_t di, uint8_t ti, char *out, size_t n) {
  uint8_t a = iic_getTinyAddr(di, ti);
  const uint8_t *u = iic_getTinyUDID(di, ti);
  if (!u) {
    out[0] = '\0';
    return;
  }
  snprintf(out, n, "0x%02X %08lX[%c]%c", a, (unsigned long)serialOf(u), iic_getLedIcon(a),
           iic_isPSAByUDID(u) ? 'P' : ' ');
}

static bool claimCanStart() {
  return !tb_isClaimed() && tb_getClaimState() == CLAIM_IDLE && tb_isProvisioned() &&
         tb_isConnected();
}

// List geometry

static uint8_t listTop() { return (menuLevel == LEVEL_ASSOCIATE) ? 2 : 1; }
static uint8_t listRows() { return (menuLevel == LEVEL_ASSOCIATE) ? 2 : 3; }

static uint8_t listLength() {
  switch (menuLevel) {
  case LEVEL_TOP:
    return NUM_TOP_ITEMS;
  case LEVEL_DRAWERS:
    return iic_getDrawerCount();
  case LEVEL_CONTAINERS:
    return iic_getTinyCount(selectedDrawer);
  case LEVEL_COMMANDS:
    return NUM_COMMANDS;
  case LEVEL_PSA_LIST:
    return stockMode() ? flatCount() : iic_getPSACount();
  case LEVEL_PSA_COMMANDS:
    return NUM_PSA_COMMANDS;
  case LEVEL_ASSOCIATE:
    return session_unassignedCount();
  case LEVEL_PICK:
    return session_itemCount();
  default:
    return 0;
  }
}

static void clampCursor() {
  int len = listLength();
  int rows = listRows();
  if (len <= 0) {
    cursorIdx = 0;
    scrollOffset = 0;
    return;
  }
  if (cursorIdx < 0) cursorIdx = 0;
  if (cursorIdx >= len) cursorIdx = len - 1;

  if (scrollOffset < 0) scrollOffset = 0;
  if (scrollOffset > len - 1) scrollOffset = len - 1;

  if (cursorIdx < scrollOffset)
    scrollOffset = cursorIdx;
  if (cursorIdx >= scrollOffset + rows)
    scrollOffset = cursorIdx - (rows - 1);
}

// Marquee for text wider than the screen

static void marqueeReset() {
  mqHeader.offset = 0;
  mqRow.offset = 0;
  mqHeader.lastMs = mqRow.lastMs = millis();
}

static uint8_t windowOffset(Marquee &m, size_t len, uint8_t width) {
  m.maxOffset = (len > width) ? (uint8_t)(len - width) : 0;
  if (m.offset > m.maxOffset)
    m.offset = 0;
  return m.offset;
}

static bool marqueeTick(Marquee &m) {
  if (m.maxOffset == 0)
    return false;
  bool atEdge = (m.offset == 0 || m.offset == m.maxOffset);
  if (millis() - m.lastMs < (atEdge ? MARQUEE_HOLD_MS : MARQUEE_STEP_MS))
    return false;
  m.lastMs = millis();
  m.offset = (m.offset >= m.maxOffset) ? 0 : m.offset + 1;
  return true;
}

static void gotoLevel(uint8_t level, int8_t cursor) {
  menuLevel = level;
  cursorIdx = cursor;
  scrollOffset = 0;
  clampCursor();
  marqueeReset();
  needsRedraw = true;
}

// Selections can go stale when a drawer or container disappears
static void validateMenu() {
  switch (menuLevel) {
  case LEVEL_CONTAINERS:
    if (selectedDrawer >= iic_getDrawerCount())
      gotoLevel(LEVEL_DRAWERS, 0);
    break;
  case LEVEL_COMMANDS:
    if (selectedDrawer >= iic_getDrawerCount())
      gotoLevel(LEVEL_DRAWERS, 0);
    else if (selectedTiny >= iic_getTinyCount(selectedDrawer))
      gotoLevel(LEVEL_CONTAINERS, 0);
    break;
  case LEVEL_PSA_COMMANDS:
    if (selectedPSA >= iic_getPSACount())
      gotoLevel(LEVEL_PSA_LIST, 0);
    break;
  default:
    break;
  }
  clampCursor();
}

// Drawing

static void printPadded(const char *text, uint8_t width, uint8_t offset = 0) {
  size_t len = strlen(text);
  if (offset > len)
    offset = len;
  const char *p = text + offset;
  uint8_t n = 0;
  while (p[n] && n < width) {
    lcd.write((uint8_t)p[n]);
    n++;
  }
  while (n < width) {
    lcd.write((uint8_t)' ');
    n++;
  }
}

static void showFeedback(const char *msg) {
  strncpy(feedbackMsg, msg, LCD_COLS);
  feedbackMsg[LCD_COLS] = '\0';
  feedbackActive = true;
  feedbackUntil = millis() + FEEDBACK_MS;
  needsRedraw = true;
}

static void headerText(char *out, size_t n) {
  out[0] = '\0';
  switch (menuLevel) {
  case LEVEL_TOP:
    if (!tb_isProvisioned())
      snprintf(out, n, "UNREGISTERED");
    else if (!wifi_isConnected())
      snprintf(out, n, "No Internet");
    else if (!tb_isConnected())
      snprintf(out, n, "No Thingsboard");
    else
      snprintf(out, n, "%s", tb_getDeviceName());
    break;
  case LEVEL_DRAWERS:
    snprintf(out, n, "Drawers");
    break;
  case LEVEL_CONTAINERS:
    snprintf(out, n, "Drawer 0x%02X Slaves", iic_getDrawerAddr(selectedDrawer));
    break;
  case LEVEL_COMMANDS: {
    const uint8_t *tu = iic_getTinyUDID(selectedDrawer, selectedTiny);
    snprintf(out, n, "Container 0x%02X%s", iic_getTinyAddr(selectedDrawer, selectedTiny),
             iic_isPSAByUDID(tu) ? " [P]" : "");
    break;
  }
  case LEVEL_PSA_LIST:
    if (stockMode()) {
      uint8_t d, t;
      const char *item = nullptr;
      if (flatAt(cursorIdx, d, t))
        item = tb_getItemForUdid(iic_getTinyUDID(d, t));
      snprintf(out, n, "%s", item ? item : "STOCK");
    } else {
      snprintf(out, n, "PSA");
    }
    break;
  case LEVEL_PSA_COMMANDS:
    snprintf(out, n, "0x%02X PSA [%s]", iic_getPSAAddr(selectedPSA),
             iic_isPSAAvailable(selectedPSA) ? "ON" : "--");
    break;
  case LEVEL_ASSOCIATE:
    snprintf(out, n, "Link container to:");
    break;
  case LEVEL_PICK: {
    const SessionItem *it = session_getItem(cursorIdx);
    snprintf(out, n, "Pick %u then press", it ? (unsigned)it->quantity : 0u);
    break;
  }
  }
}

static void drawHeader() {
  char buf[TEXT_LEN];
  uint8_t offset = 0;

  if (feedbackActive) {
    snprintf(buf, sizeof(buf), "%s", feedbackMsg);
    mqHeader.maxOffset = 0;
  } else {
    headerText(buf, sizeof(buf));
    offset = windowOffset(mqHeader, strlen(buf), LCD_COLS - 1);
  }

  lcd.setCursor(0, 0);
  printPadded(buf, LCD_COLS - 1, offset);
  lcd.write((uint8_t)(scrollOffset > 0 ? CHAR_ARROW_UP : ' '));
}

static void claimRowText(char *out, size_t n) {
  if (tb_isClaimed()) {
    snprintf(out, n, "Claimed by %s", tb_getOwnerEmail());
    return;
  }
  switch (tb_getClaimState()) {
  case CLAIM_ACTIVE:
    snprintf(out, n, "Secret: %s", tb_getClaimSecret());
    return;
  case CLAIM_EXPIRED:
    snprintf(out, n, "Expired, retry %us", (unsigned)tb_getClaimRetrySeconds());
    return;
  default:
    break;
  }
  snprintf(out, n, "%s", claimCanStart() ? "Claim Device" : "Can't claim now");
}

static void itemText(uint8_t idx, char *out, size_t n) {
  out[0] = '\0';
  switch (menuLevel) {
  case LEVEL_TOP:
    if (idx == 0)
      snprintf(out, n, "Browse Drawers");
    else if (idx == 1)
      snprintf(out, n, "%s", stockMode() ? "Browse PSA/Stock" : "Browse PSA");
    else
      claimRowText(out, n);
    break;
  case LEVEL_DRAWERS: {
    uint8_t a = iic_getDrawerAddr(idx);
    const uint8_t *u = iic_getDrawerUDID(idx);
    snprintf(out, n, "0x%02X %08lX [%c]", a, u ? (unsigned long)serialOf(u) : 0UL,
             iic_getLedIcon(a));
    break;
  }
  case LEVEL_CONTAINERS:
    containerText(selectedDrawer, idx, out, n);
    break;
  case LEVEL_COMMANDS:
    snprintf(out, n, "%s", COMMANDS[idx]);
    break;
  case LEVEL_PSA_LIST:
    if (stockMode()) {
      uint8_t d, t;
      if (flatAt(idx, d, t))
        containerText(d, t, out, n);
    } else {
      const uint8_t *u = iic_getPSAUdid(idx);
      snprintf(out, n, "0x%02X %02X%02X [%c] %s", iic_getPSAAddr(idx), u[6], u[7],
               iic_getLedIcon(iic_getPSATinyAddr(idx)),
               iic_isPSAAvailable(idx) ? "ON" : "--");
    }
    break;
  case LEVEL_PSA_COMMANDS: {
    bool ledCmd = (idx == PSA_CMD_IDX_GREEN || idx == PSA_CMD_IDX_RED);
    snprintf(out, n, "%s%s", PSA_COMMANDS[idx],
             (ledCmd && !iic_isPSAAvailable(selectedPSA)) ? " [--]" : "");
    break;
  }
  case LEVEL_ASSOCIATE: {
    uint8_t d, t;
    if (session_unassignedAt(idx, d, t))
      containerText(d, t, out, n);
    break;
  }
  case LEVEL_PICK: {
    const SessionItem *it = session_getItem(idx);
    if (it)
      snprintf(out, n, "%c%s", it->done ? '+' : ' ', it->itemCode);
    break;
  }
  }
}

static void drawList() {
  int len = listLength();
  uint8_t top = listTop();
  uint8_t rows = listRows();
  char buf[TEXT_LEN];

  for (uint8_t row = 0; row < rows; row++) {
    int idx = scrollOffset + row;
    lcd.setCursor(0, top + row);

    if (idx >= len) {
      printPadded("", LCD_COLS);
      continue;
    }

    bool isCursor = (idx == cursorIdx);
    itemText(idx, buf, sizeof(buf));
    uint8_t offset = isCursor ? windowOffset(mqRow, strlen(buf), LCD_COLS - 2) : 0;

    lcd.write((uint8_t)(isCursor ? CHAR_ARROW : ' '));
    printPadded(buf, LCD_COLS - 2, offset);
    lcd.write((uint8_t)' ');
  }

  lcd.setCursor(LCD_COLS - 1, top + rows - 1);
  if (scrollOffset + rows < len)
    lcd.write((uint8_t)CHAR_ARROW_DOWN);
  else
    lcd.write((uint8_t)' ');
}

static void redraw() {
  drawHeader();
  if (menuLevel == LEVEL_ASSOCIATE) {
    lcd.setCursor(0, 1);
    printPadded(session_currentItem(), LCD_COLS);
  }
  drawList();
  needsRedraw = false;
}

// Passive LED focus: the container under the cursor is green, the rest stay red

static void setFocus(uint8_t drawerAddr, uint8_t tinyAddr) {
  if (drawerAddr == focusDrawer && tinyAddr == focusTiny)
    return;
  if (focusTiny != 0xFF)
    iic_sendLedRed(focusDrawer, focusTiny);
  focusDrawer = drawerAddr;
  focusTiny = tinyAddr;
  if (focusTiny != 0xFF)
    iic_sendLedGreen(focusDrawer, focusTiny);
}

static void updateFocus() {
  uint8_t da = 0xFF;
  uint8_t ta = 0xFF;
  uint8_t d, t;

  switch (menuLevel) {
  case LEVEL_PSA_LIST:
    if (stockMode()) {
      if (flatAt(cursorIdx, d, t)) {
        da = iic_getDrawerAddr(d);
        ta = iic_getTinyAddr(d, t);
      }
    } else {
      da = iic_getPSADrawerAddr(cursorIdx);
      ta = iic_getPSATinyAddr(cursorIdx);
    }
    break;
  case LEVEL_ASSOCIATE:
    if (session_unassignedAt(cursorIdx, d, t)) {
      da = iic_getDrawerAddr(d);
      ta = iic_getTinyAddr(d, t);
    }
    break;
  case LEVEL_PICK: {
    const SessionItem *it = session_getItem(cursorIdx);
    if (it)
      iic_findTiny(it->udid, da, ta);
    break;
  }
  default:
    break;
  }
  setFocus(da, ta);
}

// RPC initiated sessions (associate and pick)

static void syncSession() {
  SessionType st = session_type();
  bool inSession = (menuLevel == LEVEL_ASSOCIATE || menuLevel == LEVEL_PICK);

  if (st != SESSION_NONE && !inSession) {
    prevLevel = menuLevel;
    prevCursor = cursorIdx;
    gotoLevel(st == SESSION_ASSOCIATE ? LEVEL_ASSOCIATE : LEVEL_PICK, 0);
  } else if (st == SESSION_NONE && inSession) {
    gotoLevel(prevLevel, prevCursor);
  }
}

static void finishSession() {
  if (session_type() == SESSION_NONE)
    return;
  if (!session_finish()) {
    showFeedback("Send failed, retry");
    return;
  }
  gotoLevel(prevLevel, prevCursor);
  showFeedback("Result sent");
}

// Input actions

static void goBack() {
  switch (menuLevel) {
  case LEVEL_DRAWERS:
  case LEVEL_PSA_LIST:
    gotoLevel(LEVEL_TOP, 0);
    break;
  case LEVEL_CONTAINERS:
    gotoLevel(LEVEL_DRAWERS, selectedDrawer);
    break;
  case LEVEL_COMMANDS:
    if (returnLevel == LEVEL_PSA_LIST)
      gotoLevel(LEVEL_PSA_LIST, flatIndexOf(selectedDrawer, selectedTiny));
    else
      gotoLevel(LEVEL_CONTAINERS, selectedTiny);
    break;
  case LEVEL_PSA_COMMANDS:
    gotoLevel(LEVEL_PSA_LIST, selectedPSA);
    break;
  case LEVEL_ASSOCIATE:
  case LEVEL_PICK:
    finishSession();
    break;
  default:
    break;
  }
}

static void sendResult(bool ok, const char *okMsg) {
  showFeedback(ok ? okMsg : "Send failed");
}

static void executeTop() {
  switch (cursorIdx) {
  case 0:
    gotoLevel(LEVEL_DRAWERS, 0);
    break;
  case 1:
    gotoLevel(LEVEL_PSA_LIST, 0);
    break;
  case 2:
    if (claimCanStart())
      showFeedback(tb_startClaim() ? "Claim started" : "Claim failed");
    break;
  }
}

static void executeCommand() {
  uint8_t da = iic_getDrawerAddr(selectedDrawer);
  uint8_t ta = iic_getTinyAddr(selectedDrawer, selectedTiny);
  bool isPsa = iic_isPSAByUDID(iic_getTinyUDID(selectedDrawer, selectedTiny));

  switch (cursorIdx) {
  case CMD_IDX_GREEN:
    sendResult(iic_sendLedGreen(da, ta), "Green LED sent");
    break;
  case CMD_IDX_RED:
    sendResult(iic_sendLedRed(da, ta), "Red LED sent");
    break;
  case CMD_IDX_ADD_PSA:
    if (isPsa)
      showFeedback("Already in PSA list");
    else
      showFeedback(iic_addPSA(selectedDrawer, selectedTiny) ? "PSA added + synced"
                                                            : "PSA add failed");
    break;
  case CMD_IDX_REM_PSA:
    if (!isPsa)
      showFeedback("Not in PSA list");
    else
      showFeedback(iic_removePSA(selectedDrawer, selectedTiny) ? "PSA removed+synced"
                                                               : "PSA remove failed");
    break;
  case CMD_IDX_BACK:
    goBack();
    break;
  }
}

static void executePsaCommand() {
  bool available = iic_isPSAAvailable(selectedPSA);
  uint8_t drawerAddr = iic_getPSADrawerAddr(selectedPSA);
  uint8_t tinyAddr = iic_getPSATinyAddr(selectedPSA);

  switch (cursorIdx) {
  case PSA_CMD_IDX_GREEN:
    if (available)
      sendResult(iic_sendLedGreen(drawerAddr, tinyAddr), "Green LED sent");
    else
      showFeedback("Device not on bus");
    break;
  case PSA_CMD_IDX_RED:
    if (available)
      sendResult(iic_sendLedRed(drawerAddr, tinyAddr), "Red LED sent");
    else
      showFeedback("Device not on bus");
    break;
  case PSA_CMD_IDX_REMOVE:
    showFeedback(iic_removePSAEntry(selectedPSA) ? "PSA removed+synced" : "PSA remove failed");
    gotoLevel(LEVEL_PSA_LIST, 0);
    break;
  case PSA_CMD_IDX_BACK:
    gotoLevel(LEVEL_PSA_LIST, selectedPSA);
    break;
  }
}

static void executeSession() {
  if (!session_confirm(cursorIdx)) {
    showFeedback("Cannot confirm");
    return;
  }
  if (session_isComplete()) {
    finishSession();
    return;
  }
  clampCursor();
  needsRedraw = true;
}

static void executeSelection() {
  if (listLength() == 0)
    return;

  switch (menuLevel) {
  case LEVEL_TOP:
    executeTop();
    break;
  case LEVEL_DRAWERS:
    selectedDrawer = cursorIdx;
    gotoLevel(LEVEL_CONTAINERS, 0);
    break;
  case LEVEL_CONTAINERS:
    selectedTiny = cursorIdx;
    returnLevel = LEVEL_CONTAINERS;
    gotoLevel(LEVEL_COMMANDS, 0);
    break;
  case LEVEL_COMMANDS:
    executeCommand();
    break;
  case LEVEL_PSA_LIST:
    if (stockMode()) {
      uint8_t d, t;
      if (!flatAt(cursorIdx, d, t))
        break;
      selectedDrawer = d;
      selectedTiny = t;
      returnLevel = LEVEL_PSA_LIST;
      gotoLevel(LEVEL_COMMANDS, 0);
    } else {
      selectedPSA = cursorIdx;
      gotoLevel(LEVEL_PSA_COMMANDS, 0);
    }
    break;
  case LEVEL_PSA_COMMANDS:
    executePsaCommand();
    break;
  case LEVEL_ASSOCIATE:
  case LEVEL_PICK:
    executeSession();
    break;
  }
}

static void handleEncoder() {
  noInterrupts();
  int move = encDelta;
  encDelta = 0;
  interrupts();

  if (move == 0)
    return;

  int len = listLength();
  if (len <= 0) {
    cursorIdx = 0;
    scrollOffset = 0;
    return;
  }

  int next = cursorIdx;
  int step = (move > 0) ? 1 : -1;
  int remaining = (move > 0) ? move : -move;
  while (remaining-- > 0) {
    next += step;
    if (next >= len) { next = len - 1; break; }
    if (next < 0)    { next = 0;       break; }
  }

  if (next == cursorIdx)
    return;

  cursorIdx = next;
  clampCursor();
  marqueeReset();
  needsRedraw = true;
}

static void handleButton() {
  bool state = digitalRead(ENC_SW);
  uint32_t now = millis();

  // Debounce: only consider a state change if it has been stable
  // for at least DEBOUNCE_MS. Track the candidate separately.
  static bool candidateState = HIGH;
  static uint32_t candidateSince = 0;
  static bool initialized = false;

  if (!initialized) {
    candidateState = state;
    candidateSince = now;
    lastBtnState = state;
    initialized = true;
    return;
  }

  if (state != candidateState) {
    candidateState = state;
    candidateSince = now;
    return; // wait to see if it stabilizes
  }

  if (candidateState == lastBtnState) {
    return; // no stable change yet
  }

  // Stable change confirmed
  if (now - candidateSince < DEBOUNCE_MS) {
    return; // not yet debounced
  }

  lastBtnState = candidateState;

  if (lastBtnState == LOW) {
    // ---- PRESS ----
    btnPressTime = now;
    btnHoldFired = false;
  } else {
    // ---- RELEASE ----
    if (!btnHoldFired) {
      // Short press -> execute
      executeSelection();
    }
    // If hold was fired, release does nothing extra.
    btnHoldFired = false;
  }
}

static void handleHold() {
  if (lastBtnState == LOW && !btnHoldFired) {
    if (millis() - btnPressTime >= HOLD_MS) {
      btnHoldFired = true;
      goBack();
    }
  }
}

void lcd_encoder_init() {
  lcd.begin(LCD_COLS, LCD_ROWS);
  lcd.createChar(CHAR_ARROW, charCursor);
  lcd.createChar(CHAR_ARROW_UP, charArrowU);
  lcd.createChar(CHAR_ARROW_DOWN, charArrowD);
  lcd.clear();

  pinMode(ENC_CLK, INPUT);
  pinMode(ENC_DT, INPUT);
  pinMode(ENC_SW, INPUT_PULLUP);
  // HW-040 does not have external pull up for SW

  delay(1);
  lastBtnState = digitalRead(ENC_SW);
  lastBtnChange = millis();
  btnHoldFired = false;
  btnPressTime = 0;

  attachInterrupt(digitalPinToInterrupt(ENC_CLK), onEncoderClk, FALLING);

  gotoLevel(LEVEL_TOP, 0);
}

void encoder_update() {
  handleEncoder();
  handleButton();
  handleHold();
  syncSession();
  updateFocus();

  uint32_t now = millis();
  if (feedbackActive && (int32_t)(now - feedbackUntil) >= 0) {
    feedbackActive = false;
    needsRedraw = true;
  }
  if (now - lastRefreshMs >= REFRESH_MS) {
    lastRefreshMs = now;
    if (menuLevel == LEVEL_TOP || menuLevel == LEVEL_PSA_LIST)
      needsRedraw = true;
  }
  if (marqueeTick(mqHeader))
    needsRedraw = true;
  if (marqueeTick(mqRow))
    needsRedraw = true;

  if (needsRedraw) {
    validateMenu();
    redraw();
  }
}

void encoder_requestRedraw() { needsRedraw = true; }