#include <session_manager.h>
#include <iic_manager.h>
#include <thingsboard_manager.h>

static SessionType type = SESSION_NONE;
static SessionItem items[SESSION_MAX_ITEMS];
static uint8_t itemCount = 0;
static char stockEntry[STOCK_ENTRY_LEN] = "";

static uint8_t order[SESSION_MAX_ITEMS];
static uint8_t orderCount = 0;

SessionType session_type() { return type; }

bool session_beginAssociate(const char codes[][ITEM_CODE_LEN], uint8_t count) {
  orderCount = 0;
  if (type != SESSION_NONE || count == 0 || count > SESSION_MAX_ITEMS)
    return false;
  memset(items, 0, sizeof(items));
  for (uint8_t i = 0; i < count; i++)
    snprintf(items[i].itemCode, ITEM_CODE_LEN, "%s", codes[i]);
  stockEntry[0] = '\0';
  itemCount = count;
  type = SESSION_ASSOCIATE;
  return true;
}

static bool beginList(SessionType t, const SessionItem *src, uint8_t count, const char *stock) {
  orderCount = 0;
  if (type != SESSION_NONE || count == 0 || count > SESSION_MAX_ITEMS)
    return false;
  memset(items, 0, sizeof(items));
  memcpy(items, src, count * sizeof(SessionItem));
  for (uint8_t i = 0; i < count; i++)
    items[i].done = false;
  snprintf(stockEntry, sizeof(stockEntry), "%s", stock ? stock : "");
  itemCount = count;
  type = t;
  return true;
}

bool session_beginPick(const SessionItem *src, uint8_t count, const char *stock) {
  return beginList(SESSION_PICK, src, count, stock);
}

bool session_beginPlace(const SessionItem *src, uint8_t count, const char *stock) {
  return beginList(SESSION_PLACE, src, count, stock);
}

uint8_t session_itemCount() { return itemCount; }

const SessionItem *session_getItem(uint8_t idx) {
  return (idx < itemCount) ? &items[idx] : nullptr;
}

const char *session_currentItem() {
  for (uint8_t i = 0; i < itemCount; i++) {
    if (!items[i].done)
      return items[i].itemCode;
  }
  return "";
}

const char *session_stockEntry() { return stockEntry; }

// A container can be linked if no item is attached to it and it was not used in this session
static bool eligible(const uint8_t *udid) {
  if (!udid || tb_getItemForUdid(udid))
    return false;
  for (uint8_t i = 0; i < itemCount; i++) {
    if (items[i].done && memcmp(items[i].udid, udid, SESSION_UDID_SIZE) == 0)
      return false;
  }
  return true;
}

uint8_t session_unassignedCount() {
  uint8_t n = 0;
  for (uint8_t d = 0; d < iic_getDrawerCount(); d++) {
    for (uint8_t t = 0; t < iic_getTinyCount(d); t++) {
      if (eligible(iic_getTinyUDID(d, t)))
        n++;
    }
  }
  return n;
}

bool session_unassignedAt(uint8_t idx, uint8_t &drawerIdx, uint8_t &tinyIdx) {
  uint8_t n = 0;
  for (uint8_t d = 0; d < iic_getDrawerCount(); d++) {
    for (uint8_t t = 0; t < iic_getTinyCount(d); t++) {
      if (!eligible(iic_getTinyUDID(d, t)))
        continue;
      if (n++ == idx) {
        drawerIdx = d;
        tinyIdx = t;
        return true;
      }
    }
  }
  return false;
}

bool session_addToAssociatedList(uint8_t cursor) {
  if (type != SESSION_ASSOCIATE)
    return false;
  uint8_t di, ti;
  if (!session_unassignedAt(cursor, di, ti))
    return false;
  const uint8_t *udid = iic_getTinyUDID(di, ti);
  if (!udid)
    return false;
  for (uint8_t i = 0; i < itemCount; i++) {
    if (!items[i].done) {
      memcpy(items[i].udid, udid, SESSION_UDID_SIZE);
      items[i].done = true;
      order[orderCount++] = i;
      return true;
    }
  }
  return false;
}

static bool markDone(SessionType expected, uint8_t cursor) {
  if (type != expected || cursor >= itemCount || items[cursor].done)
    return false;
  items[cursor].done = true;
  order[orderCount++] = cursor;
  return true;
}

bool session_addToPickedList(uint8_t cursor) { return markDone(SESSION_PICK, cursor); }
bool session_addToPlacedList(uint8_t cursor) { return markDone(SESSION_PLACE, cursor); }

bool session_confirm(uint8_t cursor) {
  switch (type) {
  case SESSION_ASSOCIATE:
    return session_addToAssociatedList(cursor);
  case SESSION_PICK:
    return session_addToPickedList(cursor);
  case SESSION_PLACE:
    return session_addToPlacedList(cursor);
  default:
    return false;
  }
}

bool session_isComplete() {
  if (type == SESSION_NONE)
    return false;
  for (uint8_t i = 0; i < itemCount; i++) {
    if (!items[i].done)
      return false;
  }
  return true;
}

bool session_finish() {
  if (type == SESSION_NONE)
    return true;

  const char *codes[SESSION_MAX_ITEMS];
  const char *targets[SESSION_MAX_ITEMS];
  char hex[SESSION_MAX_ITEMS][UDID_HEX_SIZE];
  uint8_t n = 0;

  // Only confirmed items are listed; an empty list is valid (nothing done)
  for (uint8_t i = 0; i < itemCount; i++) {
    if (!items[i].done)
      continue;
    codes[n] = items[i].itemCode;
    iic_udidToHex(items[i].udid, hex[n]);
    targets[n] = hex[n];
    n++;
  }

  const char *method = "associated";
  const char *stock = nullptr;
  if (type == SESSION_PICK) {
    method = "picked";
    stock = stockEntry;
  } else if (type == SESSION_PLACE) {
    method = "placed";
    stock = stockEntry;
  }

  if (!tb_sendResult(method, codes, targets, n, stock))
    return false;

  type = SESSION_NONE;
  itemCount = 0;
  orderCount = 0;
  stockEntry[0] = '\0';
  return true;
}

uint8_t session_confirmedCount() { return orderCount; }

int8_t session_undo() {
  if (type == SESSION_NONE || orderCount == 0)
    return -1;
  uint8_t idx = order[--orderCount];
  items[idx].done = false;
  if (type == SESSION_ASSOCIATE)
    memset(items[idx].udid, 0, SESSION_UDID_SIZE); // container becomes unassigned again
  return (int8_t)idx;
}