#ifndef SESSION_MANAGER_H
#define SESSION_MANAGER_H

#include <Arduino.h>

#define SESSION_MAX_ITEMS 8
#define ITEM_CODE_LEN 24
#define SESSION_UDID_SIZE 9

enum SessionType : uint8_t { SESSION_NONE, SESSION_ASSOCIATE, SESSION_PICK };

struct SessionItem {
  char itemCode[ITEM_CODE_LEN];
  uint8_t udid[SESSION_UDID_SIZE];
  uint16_t quantity;
  bool done;
};

SessionType session_type();
bool session_beginAssociate(const char codes[][ITEM_CODE_LEN], uint8_t count);
bool session_beginPick(const SessionItem *items, uint8_t count);

uint8_t session_itemCount();
const SessionItem *session_getItem(uint8_t idx);
const char *session_currentItem(); // associate: next item waiting for a container

uint8_t session_unassignedCount();
bool session_unassignedAt(uint8_t idx, uint8_t &drawerIdx, uint8_t &tinyIdx);

bool session_confirm(uint8_t cursor); // associate: link container, pick: mark item picked
bool session_isComplete();
bool session_finish(); // sends associated or picked, false keeps the session open

#endif