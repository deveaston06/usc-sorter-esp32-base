#ifndef IIC_MANAGER_H
#define IIC_MANAGER_H

#include <Arduino.h>
#include <EEPROM.h>
#include <Wire.h>
#include <arc_bus.h>

// Application commands (library commands are 0x01 to 0x06)
#define CMD_SCAN_MODULES 0x07
#define CMD_SYNC_PSA 0x08
#define CMD_LED_GREEN 0x10
#define CMD_LED_RED 0x11
#define CMD_LED_BLUE 0x12

// Typed constants so begin() picks the master overload
static const uint8_t I2C_SDA = 21;
static const uint8_t I2C_SCL = 22;
static const uint32_t I2C_FREQ = 100000;
static const int8_t PIN_ALERT = 23;

#define DRAWER_ADDR_START 0x10
#define DRAWER_ADDR_END 0x1F
#define ADDR_SPACE 0x80
#define MAX_DRAWERS 8
#define MAX_TINY_PER_DRAWER 8
#define PSA_MAX_ENTRIES 12

#define ALERT_DEBOUNCE_MS 20
#define SCAN_INTERVAL_MS 1000
#define SCAN_FAST_MS 250
#define SCAN_FAST_WINDOW_MS 3000
#define SCAN_SETTLE_MS 5
#define PSA_PACKET_GAP_MS 10
#define PROBE_GAP_MS 5

#define TINY_ENTRY_SIZE (1 + ARC_UDID_SIZE)
#define SCAN_REPLY_LEN (1 + MAX_TINY_PER_DRAWER * TINY_ENTRY_SIZE)
#define PSA_ENTRY_SIZE (ARC_UDID_SIZE + 1)

// PSA EEPROM layout: [magic][count][entry x N], entry = [udid 9][addr 1]
#define EEPROM_SIZE 256
#define EE_MAGIC_ADDR 0
#define EE_COUNT_ADDR 1
#define EE_LIST_ADDR 2
#define PSA_MAGIC 0xA5

#define LED_NONE 0
#define LED_GREEN 1
#define LED_RED 2
#define LED_BLUE 3

#define UDID_HEX_SIZE 19

struct DrawerEntry {
    uint8_t addr;
    uint8_t tinyCount;
	uint8_t udid[ARC_UDID_SIZE];
    uint8_t tinyAddrs[MAX_TINY_PER_DRAWER];
    uint8_t tinyUdids[MAX_TINY_PER_DRAWER][ARC_UDID_SIZE];
};

struct PSAEntry {
    uint8_t udid[ARC_UDID_SIZE];
    uint8_t addr;
};

void iic_init();
bool iic_update(); // returns true when drawers or containers changed

uint8_t iic_getDrawerCount();
uint8_t iic_getDrawerAddr(uint8_t idx);
uint8_t iic_getTinyCount(uint8_t drawerIdx);
uint8_t iic_getTinyAddr(uint8_t drawerIdx, uint8_t tinyIdx);
const uint8_t *iic_getTinyUDID(uint8_t drawerIdx, uint8_t tinyIdx);

bool iic_sendLedGreen(uint8_t drawerAddr, uint8_t tinyAddr);
bool iic_sendLedRed(uint8_t drawerAddr, uint8_t tinyAddr);
bool iic_sendLedBlue(uint8_t drawerAddr, uint8_t tinyAddr);
char iic_getLedIcon(uint8_t addr);

bool iic_addPSA(uint8_t drawerIdx, uint8_t tinyIdx);
bool iic_removePSA(uint8_t drawerIdx, uint8_t tinyIdx);
bool iic_removePSAEntry(uint8_t psaIdx);
uint8_t iic_getPSACount();
uint8_t iic_getPSAAddr(uint8_t idx);
const uint8_t *iic_getPSAUdid(uint8_t idx);
bool iic_isPSAByUDID(const uint8_t *udid);
bool iic_isPSAAvailable(uint8_t idx);
uint8_t iic_getPSADrawerAddr(uint8_t idx);
uint8_t iic_getPSATinyAddr(uint8_t idx);
const uint8_t *iic_getDrawerUDID(uint8_t idx);

void iic_udidToHex(const uint8_t *udid, char *out);
bool iic_hexToUdid(const char *hex, uint8_t *udid);
bool iic_findTiny(const uint8_t *udid, uint8_t &drawerAddr, uint8_t &tinyAddr);
void iic_setAllRed();

#endif