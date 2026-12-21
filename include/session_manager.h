#ifndef SESSION_MANAGER_H
#define SESSION_MANAGER_H

#include <Arduino.h>

#define SESSION_MAX_ITEMS 8
#define ITEM_CODE_LEN 48
#define SESSION_UDID_SIZE 9
#define STOCK_ENTRY_LEN 32

enum SessionType : uint8_t { SESSION_NONE, SESSION_ASSOCIATE, SESSION_PICK, SESSION_PLACE };

struct SessionItem {
  char itemCode[ITEM_CODE_LEN];
  uint8_t udid[SESSION_UDID_SIZE];
  uint16_t quantity;
  bool done;
};

SessionType session_type();

bool session_beginAssociate(const char codes[][ITEM_CODE_LEN], uint8_t count);
bool session_beginPick(const SessionItem *items, uint8_t count, const char *stockEntry);
bool session_beginPlace(const SessionItem *items, uint8_t count, const char *stockEntry);

uint8_t session_itemCount();
const SessionItem *session_getItem(uint8_t idx);
const char *session_currentItem(); // associate: next item waiting for a container
const char *session_stockEntry();  // pick/place: request ID from the RPC, "" otherwise

uint8_t session_unassignedCount();
bool session_unassignedAt(uint8_t idx, uint8_t &drawerIdx, uint8_t &tinyIdx);

// Each marks one entry as handled so it is included in the result list
bool session_addToAssociatedList(uint8_t cursor); // cursor = index in unassigned container list
bool session_addToPickedList(uint8_t cursor);     // cursor = index in item list
bool session_addToPlacedList(uint8_t cursor);     // cursor = index in item list

bool session_confirm(uint8_t cursor); // dispatches to the three functions above
bool session_isComplete();
bool session_finish(); // sends associated / picked / placed, false keeps the session open

uint8_t session_confirmedCount();
int8_t session_undo();

#endif