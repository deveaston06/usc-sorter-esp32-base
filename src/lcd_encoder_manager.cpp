#include <lcd_encoder_manager.h>
#include <LiquidCrystal.h>
#include <iic_manager.h>

static const char *TOP_ITEMS[] = {"Browse Drawers", "PSA Devices"};
static const char *COMMANDS[] = {"Green LED On", "Red LED On", "Add PSA",
                                 "Remove PSA", "Back"};
static const char *PSA_COMMANDS[] = {"Green LED On", "Red LED On",
                                     "Remove PSA", "Back"};

#define NUM_TOP_ITEMS (sizeof(TOP_ITEMS) / sizeof(TOP_ITEMS[0]))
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
static bool needsRedraw = true;

static char feedbackMsg[LCD_COLS + 1];
static bool feedbackActive = false;
static uint32_t feedbackUntil = 0;

static volatile int encDelta = 0;
static volatile uint32_t lastEncUs = 0;

static bool lastBtnState = HIGH;
static uint32_t lastBtnChange = 0;
static uint32_t btnPressTime = 0;
static bool btnHoldFired = false;

static void IRAM_ATTR onEncoderClk() {
    uint32_t now = micros();
    if (now - lastEncUs < ENC_DEBOUNCE_US)
        return;
    lastEncUs = now;
    if (digitalRead(ENC_DT) == HIGH)
        encDelta = encDelta + 1;
    else
        encDelta = encDelta - 1;
}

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
            return iic_getPSACount();
        case LEVEL_PSA_COMMANDS:
            return NUM_PSA_COMMANDS;
        default:
            return 0;
    }
}

static void clampCursor() {
    int len = listLength();
    if (len == 0) {
        cursorIdx = 0;
        scrollOffset = 0;
        return;
    }
    if (cursorIdx < 0)
        cursorIdx = 0;
    if (cursorIdx >= len)
        cursorIdx = len - 1;
    if (cursorIdx < scrollOffset)
        scrollOffset = cursorIdx;
    if (cursorIdx >= scrollOffset + VISIBLE_ROWS)
        scrollOffset = cursorIdx - (VISIBLE_ROWS - 1);
}

static void gotoLevel(uint8_t level, int8_t cursor) {
    menuLevel = level;
    cursorIdx = cursor;
    scrollOffset = 0;
    clampCursor();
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

static void printPadded(const char *text, uint8_t width) {
    uint8_t n = 0;
    while (text[n] && n < width) {
        lcd.write((uint8_t)text[n]);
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

static void drawHeader() {
    char buf[LCD_COLS + 1];
    buf[0] = '\0';

    if (feedbackActive) {
        snprintf(buf, sizeof(buf), "%s", feedbackMsg);
    } else {
        switch (menuLevel) {
            case LEVEL_TOP:
                snprintf(buf, sizeof(buf), "Main Menu");
                break;
            case LEVEL_DRAWERS:
                snprintf(buf, sizeof(buf), "Drawers");
                break;
            case LEVEL_CONTAINERS:
                snprintf(buf, sizeof(buf), "Drawer 0x%02X", iic_getDrawerAddr(selectedDrawer));
                break;
            case LEVEL_COMMANDS: {
                const uint8_t *tu = iic_getTinyUDID(selectedDrawer, selectedTiny);
                snprintf(buf, sizeof(buf), "0x%02X %s",
                        iic_getTinyAddr(selectedDrawer, selectedTiny),
                        iic_isPSAByUDID(tu) ? "[PSA]" : "");
                break;
            }
            case LEVEL_PSA_LIST:
                snprintf(buf, sizeof(buf), "PSA Devices");
                break;
            case LEVEL_PSA_COMMANDS:
                snprintf(buf, sizeof(buf), "0x%02X PSA [%s]", iic_getPSAAddr(selectedPSA),
                        iic_isPSAAvailable(selectedPSA) ? "ON" : "--");
                break;
        }
    }

    lcd.setCursor(0, 0);
    printPadded(buf, LCD_COLS - 1);
    if (scrollOffset > 0)
        lcd.write((uint8_t)CHAR_ARROW_UP);
    else
        lcd.write((uint8_t)' ');
}

static void itemText(uint8_t idx, char *out, size_t n) {
    switch (menuLevel) {
        case LEVEL_TOP:
            snprintf(out, n, "%s", TOP_ITEMS[idx]);
            break;
        case LEVEL_DRAWERS: {
            uint8_t a = iic_getDrawerAddr(idx);
            snprintf(out, n, "Drawer 0x%02X [%c]", a, iic_getLedIcon(a));
            break;
        }
        case LEVEL_CONTAINERS: {
            uint8_t a = iic_getTinyAddr(selectedDrawer, idx);
            const uint8_t *u = iic_getTinyUDID(selectedDrawer, idx);
            snprintf(out, n, "ATtiny 0x%02X [%c][%c]", a, iic_getLedIcon(a),
                    iic_isPSAByUDID(u) ? 'P' : ' ');
            break;
        }
        case LEVEL_COMMANDS:
            snprintf(out, n, "%s", COMMANDS[idx]);
            break;
        case LEVEL_PSA_LIST: {
            const uint8_t *u = iic_getPSAUdid(idx);
            snprintf(out, n, "0x%02X %02X%02X [%c] %s", iic_getPSAAddr(idx), u[6], u[7],
                    iic_getLedIcon(iic_getPSATinyAddr(idx)),
                    iic_isPSAAvailable(idx) ? "ON" : "--");
            break;
        }
        case LEVEL_PSA_COMMANDS: {
            bool ledCmd = (idx == PSA_CMD_IDX_GREEN || idx == PSA_CMD_IDX_RED);
            snprintf(out, n, "%s%s", PSA_COMMANDS[idx],
                    (ledCmd && !iic_isPSAAvailable(selectedPSA)) ? " [--]" : "");
            break;
        }
        default:
            out[0] = '\0';
            break;
    }
}

static void drawList() {
    int len = listLength();
    char buf[LCD_COLS + 1];

    for (uint8_t row = 0; row < VISIBLE_ROWS; row++) {
        int idx = scrollOffset + row;
        lcd.setCursor(0, row + 1);

        if (idx >= len) {
            printPadded("", LCD_COLS);
            continue;
        }

        lcd.write((uint8_t)(idx == cursorIdx ? CHAR_ARROW : ' '));
        itemText(idx, buf, sizeof(buf));
        printPadded(buf, LCD_COLS - 2);
        lcd.write((uint8_t)' ');
    }

    lcd.setCursor(LCD_COLS - 1, VISIBLE_ROWS);
    if (scrollOffset + VISIBLE_ROWS < len)
        lcd.write((uint8_t)CHAR_ARROW_DOWN);
    else
        lcd.write((uint8_t)' ');
}

static void redraw() {
    drawHeader();
    drawList();
    needsRedraw = false;
}

static void sendResult(bool ok, const char *okMsg) {
    showFeedback(ok ? okMsg : "Send failed");
}

static void executeSelection() {
    if (listLength() == 0)
        return;

    switch (menuLevel) {
        case LEVEL_TOP:
            gotoLevel(cursorIdx == 0 ? LEVEL_DRAWERS : LEVEL_PSA_LIST, 0);
            break;

        case LEVEL_DRAWERS:
            selectedDrawer = cursorIdx;
            gotoLevel(LEVEL_CONTAINERS, 0);
            break;

        case LEVEL_CONTAINERS:
            selectedTiny = cursorIdx;
            gotoLevel(LEVEL_COMMANDS, 0);
            break;

        case LEVEL_COMMANDS: {
            uint8_t da = iic_getDrawerAddr(selectedDrawer);
            uint8_t ta = iic_getTinyAddr(selectedDrawer, selectedTiny);
            const uint8_t *tu = iic_getTinyUDID(selectedDrawer, selectedTiny);
            bool isPsa = iic_isPSAByUDID(tu);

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
                showFeedback(iic_removePSA(selectedDrawer, selectedTiny)
                                ? "PSA removed+synced"
                                : "PSA remove failed");
            break;
            case CMD_IDX_BACK:
            gotoLevel(LEVEL_CONTAINERS, selectedTiny);
            break;
            }
            break;
        }

        case LEVEL_PSA_LIST:
            selectedPSA = cursorIdx;
            gotoLevel(LEVEL_PSA_COMMANDS, 0);
            break;

        case LEVEL_PSA_COMMANDS: {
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
            showFeedback(iic_removePSAEntry(selectedPSA) ? "PSA removed+synced"
                                                        : "PSA remove failed");
            gotoLevel(LEVEL_PSA_LIST, 0);
            break;
            case PSA_CMD_IDX_BACK:
            gotoLevel(LEVEL_PSA_LIST, selectedPSA);
            break;
            }
            break;
        }
    }
}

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
        gotoLevel(LEVEL_CONTAINERS, selectedTiny);
        break;
    case LEVEL_PSA_COMMANDS:
        gotoLevel(LEVEL_PSA_LIST, selectedPSA);
        break;
    default:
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
    int next = cursorIdx + move;
    if (next >= len)
        next = len - 1;
    if (next < 0)
        next = 0;
    cursorIdx = next;
    clampCursor();
    needsRedraw = true;
}

static void handleButton() {
    bool state = digitalRead(ENC_SW);
    uint32_t now = millis();

    if (state != lastBtnState && now - lastBtnChange >= DEBOUNCE_MS) {
        lastBtnChange = now;
        lastBtnState = state;
        if (state == LOW) {
            btnPressTime = now;
            btnHoldFired = false;
        } else if (!btnHoldFired) {
            executeSelection();
        }
    }

    if (lastBtnState == LOW && !btnHoldFired && now - btnPressTime >= HOLD_MS) {
        btnHoldFired = true;
        goBack();
    }
}

void lcd_encoder_init() {
    lcd.begin(LCD_COLS, LCD_ROWS);
    lcd.createChar(CHAR_ARROW, charCursor);
    lcd.createChar(CHAR_ARROW_UP, charArrowU);
    lcd.createChar(CHAR_ARROW_DOWN, charArrowD);
    lcd.clear();

    pinMode(ENC_CLK, INPUT_PULLUP);
    pinMode(ENC_DT, INPUT_PULLUP);
    pinMode(ENC_SW, INPUT_PULLUP);
    lastBtnState = digitalRead(ENC_SW);
    attachInterrupt(digitalPinToInterrupt(ENC_CLK), onEncoderClk, FALLING);

    menuLevel = LEVEL_TOP;
    cursorIdx = 0;
    scrollOffset = 0;
    needsRedraw = true;
}

void encoder_update() {
    handleEncoder();
    handleButton();

    if (feedbackActive && (int32_t)(millis() - feedbackUntil) >= 0) {
        feedbackActive = false;
        needsRedraw = true;
    }

    if (needsRedraw) {
        validateMenu();
        redraw();
    }
}

void encoder_requestRedraw() { needsRedraw = true; }