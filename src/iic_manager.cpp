#include <iic_manager.h>

static ARCBus bus(&Wire);

static DrawerEntry drawers[MAX_DRAWERS];
static uint8_t drawerCount = 0;

static PSAEntry psaEntries[PSA_MAX_ENTRIES];
static uint8_t psaCount = 0;

static uint8_t ledState[ADDR_SPACE];
static uint8_t libSeen = 0;
static uint32_t lastScanMs = 0;
static uint32_t fastScanUntilMs = 0;

// PSA EEPROM

static void psaLoad() {
    psaCount = 0;
    if (EEPROM.read(EE_MAGIC_ADDR) != PSA_MAGIC)
        return;
    uint8_t count = EEPROM.read(EE_COUNT_ADDR);
    if (count > PSA_MAX_ENTRIES)
        return;
    for (uint8_t i = 0; i < count; i++) {
        uint16_t base = EE_LIST_ADDR + i * PSA_ENTRY_SIZE;
        for (uint8_t j = 0; j < ARC_UDID_SIZE; j++)
            psaEntries[i].udid[j] = EEPROM.read(base + j);
        psaEntries[i].addr = EEPROM.read(base + ARC_UDID_SIZE);
    }
    psaCount = count;
}

static void psaSave() {
    EEPROM.write(EE_MAGIC_ADDR, PSA_MAGIC);
    EEPROM.write(EE_COUNT_ADDR, psaCount);
    for (uint8_t i = 0; i < psaCount; i++) {
        uint16_t base = EE_LIST_ADDR + i * PSA_ENTRY_SIZE;
        for (uint8_t j = 0; j < ARC_UDID_SIZE; j++)
            EEPROM.write(base + j, psaEntries[i].udid[j]);
        EEPROM.write(base + ARC_UDID_SIZE, psaEntries[i].addr);
    }
    EEPROM.commit();
}

// Lookup helpers

static bool udidEqual(const uint8_t *a, const uint8_t *b) {
    return memcmp(a, b, ARC_UDID_SIZE) == 0;
}

static int8_t psaFindByUdid(const uint8_t *udid) {
    if (!udid)
        return -1;
    for (uint8_t i = 0; i < psaCount; i++) {
        if (udidEqual(psaEntries[i].udid, udid))
            return i;
    }
    return -1;
}

static int8_t drawerFind(uint8_t addr) {
    for (uint8_t i = 0; i < drawerCount; i++) {
        if (drawers[i].addr == addr)
            return i;
    }
    return -1;
}

static bool findTinyByUdid(const uint8_t *udid, uint8_t &di, uint8_t &ti) {
    for (di = 0; di < drawerCount; di++) {
        for (ti = 0; ti < drawers[di].tinyCount; ti++) {
            if (udidEqual(drawers[di].tinyUdids[ti], udid))
                return true;
        }
    }
    return false;
}

// PSA sync
// Frame: [CMD_SYNC_PSA][count][index][udid 9][addr], one frame per entry.
// When count is 0 the frame is only [CMD_SYNC_PSA][0][0].

static void syncPSAToDrawer(uint8_t drawerAddr) {
    uint8_t pkt[3 + PSA_ENTRY_SIZE];
    pkt[0] = CMD_SYNC_PSA;
    pkt[1] = psaCount;

    if (psaCount == 0) {
        pkt[2] = 0;
        bus.transmit(drawerAddr, pkt, 3);
        return;
    }

    for (uint8_t i = 0; i < psaCount; i++) {
        pkt[2] = i;
        memcpy(&pkt[3], psaEntries[i].udid, ARC_UDID_SIZE);
        pkt[3 + ARC_UDID_SIZE] = psaEntries[i].addr;
        bus.transmit(drawerAddr, pkt, 3 + PSA_ENTRY_SIZE);
        delay(PSA_PACKET_GAP_MS);
    }
}

static void syncPSAAll() {
    for (uint8_t i = 0; i < drawerCount; i++)
        syncPSAToDrawer(drawers[i].addr);
}

// A container is on a different address than its PSA says
static bool tinyNeedsPsaHeal(const DrawerEntry &d) {
    for (uint8_t i = 0; i < d.tinyCount; i++) {
        int8_t p = psaFindByUdid(d.tinyUdids[i]);
        if (p >= 0 && psaEntries[p].addr != d.tinyAddrs[i])
            return true;
    }
    return false;
}

// Drawer table
// Scan reply (fixed length, padded with 0xFF):
// [count][addr udid 9] x MAX_TINY_PER_DRAWER

static bool fetchTinyList(DrawerEntry &d, bool &changed) {
    changed = false;

    uint8_t cmd = CMD_SCAN_MODULES;
    if (bus.transmit(d.addr, &cmd, 1) != 0)
        return false;
    delay(SCAN_SETTLE_MS);

    uint8_t buf[SCAN_REPLY_LEN];
    if (bus.request(d.addr, buf, SCAN_REPLY_LEN) < SCAN_REPLY_LEN)
        return false;

    DrawerEntry next = {};
    next.addr = d.addr;
    memcpy(next.udid, d.udid, ARC_UDID_SIZE);
    uint8_t count = buf[0];
    if (count > MAX_TINY_PER_DRAWER)
        count = MAX_TINY_PER_DRAWER;
    next.tinyCount = count;

    uint8_t pos = 1;
    for (uint8_t i = 0; i < count; i++) {
        next.tinyAddrs[i] = buf[pos++];
        memcpy(next.tinyUdids[i], &buf[pos], ARC_UDID_SIZE);
        pos += ARC_UDID_SIZE;
    }

    if (next.tinyCount != d.tinyCount) {
        changed = true;
    } else {
        for (uint8_t i = 0; i < count; i++) {
            if (next.tinyAddrs[i] != d.tinyAddrs[i] ||
                !udidEqual(next.tinyUdids[i], d.tinyUdids[i])) {
                changed = true;
                break;
            }
        }
    }

    if (changed) {
        for (uint8_t i = 0; i < d.tinyCount; i++) {
            bool stillThere = false;
            for (uint8_t j = 0; j < next.tinyCount; j++) {
                if (next.tinyAddrs[j] == d.tinyAddrs[i] &&
                    udidEqual(next.tinyUdids[j], d.tinyUdids[i])) {
                    stillThere = true;
                    break;
                }
            }
            if (!stillThere && d.tinyAddrs[i] < ADDR_SPACE)
                ledState[d.tinyAddrs[i]] = LED_NONE;
        }
        d = next;
    }
    return true;
}

static void removeDrawerAt(uint8_t idx) {
    DrawerEntry &d = drawers[idx];
    bus.forgetDevice(d.addr);
    for (uint8_t i = 0; i < d.tinyCount; i++) {
        if (d.tinyAddrs[i] < ADDR_SPACE)
        ledState[d.tinyAddrs[i]] = LED_NONE;
    }
    if (d.addr < ADDR_SPACE)
        ledState[d.addr] = LED_NONE;

    for (uint8_t j = idx; j + 1 < drawerCount; j++)
        drawers[j] = drawers[j + 1];
    drawerCount--;
}

static bool addNewDrawers() {
    bool added = false;
    for (uint8_t i = 0; i < bus.getDeviceCount(); i++) {
        ARCDeviceRecord rec;
        if (!bus.getDevice(i, rec))
            continue;
        if (drawerFind(rec.assignedAddr) >= 0 || drawerCount >= MAX_DRAWERS)
            continue;

        DrawerEntry &d = drawers[drawerCount++];
        memset(&d, 0, sizeof(d));
        d.addr = rec.assignedAddr;
        memcpy(d.udid, rec.udid, ARC_UDID_SIZE);

        bus.probe(d.addr);
        bool changed;
        fetchTinyList(d, changed);
        added = true;
    }

    if (added) {
        syncPSAAll();
        fastScanUntilMs = millis() + SCAN_FAST_WINDOW_MS;
    }
    return added;
}

static bool periodicScan() {
    bool changed = false;
    for (uint8_t i = drawerCount; i-- > 0;) {
        if (!bus.probe(drawers[i].addr)) {
            removeDrawerAt(i);
            changed = true;
            continue;
        }
        bool tinyChanged = false;
        if (fetchTinyList(drawers[i], tinyChanged) && tinyChanged)
            changed = true;
        if (tinyNeedsPsaHeal(drawers[i]))
            syncPSAToDrawer(drawers[i].addr);
    }
    return changed;
}

// LED
// Frame: [CMD_LED_x][tiny addr], sent to the drawer address.

static bool sendLed(uint8_t cmd, uint8_t state, uint8_t drawerAddr,
                    uint8_t tinyAddr) {
    if (drawerAddr >= ADDR_SPACE || tinyAddr >= ADDR_SPACE)
        return false;
    uint8_t pkt[2] = {cmd, tinyAddr};
    if (bus.transmit(drawerAddr, pkt, sizeof(pkt)) != 0)
        return false;
    ledState[drawerAddr] = state;
    ledState[tinyAddr] = state;
    return true;
}

bool iic_sendLedGreen(uint8_t drawerAddr, uint8_t tinyAddr) {
    return sendLed(CMD_LED_GREEN, LED_GREEN, drawerAddr, tinyAddr);
}

bool iic_sendLedRed(uint8_t drawerAddr, uint8_t tinyAddr) {
    return sendLed(CMD_LED_RED, LED_RED, drawerAddr, tinyAddr);
}

bool iic_sendLedBlue(uint8_t drawerAddr, uint8_t tinyAddr) {
    return sendLed(CMD_LED_BLUE, LED_BLUE, drawerAddr, tinyAddr);
}

char iic_getLedIcon(uint8_t addr) {
    if (addr >= ADDR_SPACE)
        return '?';
    switch (ledState[addr]) {
        case LED_GREEN:
            return 'G';
        case LED_RED:
            return 'R';
        case LED_BLUE:
            return 'B';
        default:
            return '?';
    }
}

static int hexNibble(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

void iic_udidToHex(const uint8_t *udid, char *out) {
  static const char digits[] = "0123456789ABCDEF";
  for (uint8_t i = 0; i < ARC_UDID_SIZE; i++) {
    out[2 * i] = digits[udid[i] >> 4];
    out[2 * i + 1] = digits[udid[i] & 0x0F];
  }
  out[2 * ARC_UDID_SIZE] = '\0';
}

bool iic_hexToUdid(const char *hex, uint8_t *udid) {
  if (!hex || strlen(hex) != 2 * ARC_UDID_SIZE)
    return false;
  for (uint8_t i = 0; i < ARC_UDID_SIZE; i++) {
    int hi = hexNibble(hex[2 * i]);
    int lo = hexNibble(hex[2 * i + 1]);
    if (hi < 0 || lo < 0)
      return false;
    udid[i] = (uint8_t)((hi << 4) | lo);
  }
  return true;
}

bool iic_findTiny(const uint8_t *udid, uint8_t &drawerAddr, uint8_t &tinyAddr) {
  uint8_t di, ti;
  if (!udid || !findTinyByUdid(udid, di, ti))
    return false;
  drawerAddr = drawers[di].addr;
  tinyAddr = drawers[di].tinyAddrs[ti];
  return true;
}

void iic_setAllRed() {
  for (uint8_t d = 0; d < drawerCount; d++) {
    for (uint8_t t = 0; t < drawers[d].tinyCount; t++)
      sendLed(CMD_LED_RED, LED_RED, drawers[d].addr, drawers[d].tinyAddrs[t]);
  }
}

// PSA management

static void psaRemoveAt(uint8_t idx) {
    for (uint8_t j = idx; j + 1 < psaCount; j++)
        psaEntries[j] = psaEntries[j + 1];
    psaCount--;
    psaSave();
    syncPSAAll();
}

bool iic_addPSA(uint8_t drawerIdx, uint8_t tinyIdx) {
    const uint8_t *udid = iic_getTinyUDID(drawerIdx, tinyIdx);
    uint8_t addr = iic_getTinyAddr(drawerIdx, tinyIdx);
    if (!udid || addr == 0xFF)
        return false;
    if (psaFindByUdid(udid) >= 0 || psaCount >= PSA_MAX_ENTRIES)
        return false;
    for (uint8_t i = 0; i < psaCount; i++) {
        if (psaEntries[i].addr == addr)
            return false;
    }

    memcpy(psaEntries[psaCount].udid, udid, ARC_UDID_SIZE);
    psaEntries[psaCount].addr = addr;
    psaCount++;
    psaSave();
    syncPSAAll();
    return true;
}

bool iic_removePSA(uint8_t drawerIdx, uint8_t tinyIdx) {
    int8_t idx = psaFindByUdid(iic_getTinyUDID(drawerIdx, tinyIdx));
    if (idx < 0)
        return false;
    psaRemoveAt(idx);
    return true;
}

bool iic_removePSAEntry(uint8_t psaIdx) {
    if (psaIdx >= psaCount)
        return false;
    psaRemoveAt(psaIdx);
    return true;
}

bool iic_isPSAByUDID(const uint8_t *udid) { return psaFindByUdid(udid) >= 0; }

bool iic_isPSAAvailable(uint8_t idx) {
    if (idx >= psaCount)
        return false;
    uint8_t di, ti;
    return findTinyByUdid(psaEntries[idx].udid, di, ti);
}

uint8_t iic_getPSADrawerAddr(uint8_t idx) {
    uint8_t di, ti;
    if (idx >= psaCount || !findTinyByUdid(psaEntries[idx].udid, di, ti))
        return 0xFF;
    return drawers[di].addr;
}

// Current address of the PSA device on the bus, which may differ from its PSA
uint8_t iic_getPSATinyAddr(uint8_t idx) {
    uint8_t di, ti;
    if (idx >= psaCount || !findTinyByUdid(psaEntries[idx].udid, di, ti))
        return 0xFF;
    return drawers[di].tinyAddrs[ti];
}

uint8_t iic_getPSACount() { return psaCount; }

uint8_t iic_getPSAAddr(uint8_t idx) {
    return (idx < psaCount) ? psaEntries[idx].addr : 0xFF;
}

const uint8_t *iic_getPSAUdid(uint8_t idx) {
    return (idx < psaCount) ? psaEntries[idx].udid : nullptr;
}

// Getters

uint8_t iic_getDrawerCount() { return drawerCount; }

uint8_t iic_getDrawerAddr(uint8_t idx) {
    return (idx < drawerCount) ? drawers[idx].addr : 0xFF;
}

uint8_t iic_getTinyCount(uint8_t drawerIdx) {
    return (drawerIdx < drawerCount) ? drawers[drawerIdx].tinyCount : 0;
}

uint8_t iic_getTinyAddr(uint8_t drawerIdx, uint8_t tinyIdx) {
    if (drawerIdx >= drawerCount || tinyIdx >= drawers[drawerIdx].tinyCount)
        return 0xFF;
    return drawers[drawerIdx].tinyAddrs[tinyIdx];
}

const uint8_t *iic_getTinyUDID(uint8_t drawerIdx, uint8_t tinyIdx) {
    if (drawerIdx >= drawerCount || tinyIdx >= drawers[drawerIdx].tinyCount)
        return nullptr;
    return drawers[drawerIdx].tinyUdids[tinyIdx];
}

const uint8_t *iic_getDrawerUDID(uint8_t idx) {
  return (idx < drawerCount) ? drawers[idx].udid : nullptr;
}

// Init and update

void iic_init() {
    EEPROM.begin(EEPROM_SIZE);
    psaLoad();
    memset(ledState, LED_NONE, sizeof(ledState));

    bus.begin(I2C_SDA, I2C_SCL, I2C_FREQ);
    bus.enableHotPlugAlert(PIN_ALERT, ALERT_DEBOUNCE_MS, DRAWER_ADDR_START,
                            DRAWER_ADDR_END);
    bus.runEnumeration(DRAWER_ADDR_START, DRAWER_ADDR_END);

    libSeen = 0;
    addNewDrawers();
    lastScanMs = millis();
}

bool iic_update() {
    bool changed = false;

    bus.update();
    if (addNewDrawers())
        changed = true;

    uint32_t now = millis();
    uint32_t interval = ((int32_t)(now - fastScanUntilMs) < 0) ? SCAN_FAST_MS : SCAN_INTERVAL_MS;
    if (now - lastScanMs >= interval) {
        lastScanMs = now;
        if (periodicScan())
            changed = true;
    }
    return changed;
}