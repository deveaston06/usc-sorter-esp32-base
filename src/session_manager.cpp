#include <session_manager.h>
#include <iic_manager.h>
#include <thingsboard_manager.h>

static SessionType type = SESSION_NONE;
static SessionItem items[SESSION_MAX_ITEMS];
static uint8_t itemCount = 0;

SessionType session_type() { return type; }

bool session_beginAssociate(const char codes[][ITEM_CODE_LEN], uint8_t count) {
  if (type != SESSION_NONE || count == 0 || count > SESSION_MAX_ITEMS)
    return false;
  memset(items, 0, sizeof(items));
  for (uint8_t i = 0; i < count; i++)
    snprintf(items[i].itemCode, ITEM_CODE_LEN, "%s", codes[i]);
  itemCount = count;
  type = SESSION_ASSOCIATE;
  return true;
}

bool session_beginPick(const SessionItem *src, uint8_t count) {
  if (type != SESSION_NONE || count == 0 || count > SESSION_MAX_ITEMS)
    return false;
  memset(items, 0, sizeof(items));
  memcpy(items, src, count * sizeof(SessionItem));
  itemCount = count;
  type = SESSION_PICK;
  return true;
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

bool session_confirm(uint8_t cursor) {
  if (type == SESSION_ASSOCIATE) {
    uint8_t di, ti;
    if (!session_unassignedAt(cursor, di, ti))
      return false;
    for (uint8_t i = 0; i < itemCount; i++) {
      if (!items[i].done) {
        memcpy(items[i].udid, iic_getTinyUDID(di, ti), SESSION_UDID_SIZE);
        items[i].done = true;
        return true;
      }
    }
    return false;
  }

  if (type == SESSION_PICK && cursor < itemCount) {
    items[cursor].done = true;
    return true;
  }
  return false;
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

  for (uint8_t i = 0; i < itemCount; i++) {
    if (!items[i].done)
      continue;
    codes[n] = items[i].itemCode;
    iic_udidToHex(items[i].udid, hex[n]);
    targets[n] = hex[n];
    n++;
  }

  const char *method = (type == SESSION_ASSOCIATE) ? "associated" : "picked";
  if (!tb_sendResult(method, codes, targets, n))
    return false;

  type = SESSION_NONE;
  itemCount = 0;
  return true;
}